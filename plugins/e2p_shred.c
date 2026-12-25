/* $Id: e2p_shred.c 2979 2013-11-30 05:42:37Z tpgww $

Copyright (C) 2013-2017 tooar <tooar@emelfm2.net>

This file is part of emelFM2.
emelFM2 is free software; for the most part you can redistribute it and/or
modify it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 3, or (at your option) any
later version.

emelFM2 is distributed in the hope that it will be useful, but
WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
emelFM2; see the file GPL. If not, see http://www.gnu.org/licenses.
*/

#include "emelfm2.h"

#include <fcntl.h>
#include <string.h>

#include "e2_plugins.h"
#include "e2_dialog.h"
#include "e2_task.h"
#include "e2_fs.h"
#include "e2_filestore.h"

#ifdef _LARGEFILE_SOURCE	//if we cater for "large" files (DEFAULT)
# define csize_t guint64
#else //if we cater only for files up to 2 GB (NOT the default)
# define csize_t guint32
#endif

//signature component, must match 'core' of this file name and likewise for corresponding icon file name
#define ANAME "shred"

static PluginIface iface;

static gboolean _e2p_shredQ (E2_ActionTaskData *qed);

//programs whose contents are used for overwriting
typedef struct
{
	gchar *dir;		//absolute path, localised
	GPtrArray *names;	//localised names of the items in dir
} E2P_ShredSource;

/**
@brief get an unused random name for @a localpath, in the same directory
The directory isn't changed because the item is going to be deleted there, so
that's writable, and nothing needs to be copied to another filesystem
@param localpath absolute path of item to be processed, localised string

@return newly-allocated path string (localised), or NULL if nothing suitable is found
*/
static gchar *_e2p_shred_getpath (VPATH *localpath)
{
	const gchar *s = strrchr (VPCSTR (localpath), G_DIR_SEPARATOR);
	gsize dirlen = (s == NULL) ? 0 : s - VPCSTR (localpath) + 1;
	guint attempt;

	for (attempt = 0; attempt < 100; attempt++)
	{
		guint i, len = g_random_int_range (8, 21);
		GString *path = g_string_new_len (VPCSTR (localpath), dirlen);
		for (i = 0; i < len; i++)
			g_string_append_c (path, (gchar) g_random_int_range ('a', 'z' + 1));

		struct stat sb;
#ifdef E2_VFS
		VPATH ddata = { path->str, localpath->spacedata };
		if (e2_fs_lstat (&ddata, &sb E2_ERR_NONE()) && errno == ENOENT)
#else
		if (e2_fs_lstat (path->str, &sb) && errno == ENOENT)
#endif
			return g_string_free (path, FALSE);
		g_string_free (path, TRUE);
	}
	return NULL;
}
/**
@brief change name & some times & some permissions of @a localpath, then delete it
If the item can't be deleted, it gets its former name again.
@param localpath absolute path of item to be processed, localised string
@param mode type and permissions of the item, as found by lstat()

@return TRUE if deletion succeeds, otherwise errno (or its VFS counterpart) is set
*/
static gboolean _e2p_shred_hide_item (VPATH *localpath, mode_t mode E2_ERR_ARG())
{
	//rename item (which changes its ctime to now)
	gchar *newpath = _e2p_shred_getpath (localpath);
#ifdef E2_VFS
	VPATH ddata = { newpath, localpath->spacedata };
	VPATH *newlocal = &ddata;
#else
	VPATH *newlocal = newpath;
#endif
	if (newpath != NULL && e2_fs_rename (localpath, newlocal E2_ERR_NONE()))
	{
		g_free (newpath);
		newpath = NULL;
	}
	if (newpath == NULL)
	{
		printd (WARN, "Cannot rename %s", VPCSTR(localpath));
		newlocal = localpath;	//deletion will probably fail too, that's reported
	}
	//these would affect the target of a link
	if (!S_ISLNK (mode))
	{
		//cuz we probably overwrote file with content from executable(s)
		if (e2_fs_chmod (newlocal, 0700 E2_ERR_NONE()))
			printd (WARN, "Cannot change permissions of %s", VPCSTR(localpath));
		//mask file m, atimes - random dates in the last year
		//ctime can only be changed by temporarily altering system time,
		//probably not a good thing and needs superuser privilege
		time_t now = time (NULL);
		struct utimbuf tb;
		tb.modtime = now - g_random_int_range (24 * 3600, 365 * 24 * 3600);
		tb.actime = tb.modtime + g_random_int_range (0, 24 * 3600);
		e2_fs_utime (newlocal, &tb E2_ERR_NONE());
	}

	//this doesn't delete a directory which still contains something
	if (e2_fs_remove (newlocal E2_ERR_SAMEARG()) == 0)
	{
		g_free (newpath);
		return TRUE;
	}

	if (newpath != NULL)
	{
		gint err = errno;
		e2_fs_rename (newlocal, localpath E2_ERR_NONE());
		if (!S_ISLNK (mode))
			e2_fs_chmod (localpath, mode & ALLPERMS E2_ERR_NONE());
		g_free (newpath);
		errno = err;
	}
	return FALSE;
}
/**
@brief find items whose contents can be used for overwriting others
This is an alternative to storing some sequence of data that is readily
recognizable as over-written data
@param source pointer to data to be filled

@return
*/
static void _e2p_shred_get_source (E2P_ShredSource *source)
{
	const gchar *name;
	GDir *dir;
	gchar *found = g_find_program_in_path ("sh");

	source->dir = (found != NULL) ? g_path_get_dirname (found) : g_strdup ("/bin");
	source->names = g_ptr_array_new ();
	g_free (found);
	dir = g_dir_open (source->dir, 0, NULL);
	if (dir != NULL)
	{
		while ((name = g_dir_read_name (dir)) != NULL)
			g_ptr_array_add (source->names, g_strdup (name));
		g_dir_close (dir);
	}
}
static void _e2p_shred_clear_source (E2P_ShredSource *source)
{
	g_ptr_array_foreach (source->names, (GFunc) g_free, NULL);
	g_ptr_array_free (source->names, TRUE);
	g_free (source->dir);
}
/**
@brief fill @a buffer with the contents of some program, or else random data

@param source data about the available programs
@param buffer pointer to buffer to be overwritten
@param buffersize size of @a buffer

@return
*/
static void _e2p_shred_fill_buffer (E2P_ShredSource *source, guchar *buffer,
	gsize buffersize)
{
	guint attempt;
	gsize i;
	for (attempt = 0; attempt < 20 && source->names->len > 0; attempt++)
	{
		const gchar *name = g_ptr_array_index (source->names,
			g_random_int_range (0, source->names->len));
		gchar *filepath = g_build_filename (source->dir, name, NULL);
		//don't wait if it's a fifo or such
		gint fdesc = e2_fs_safeopen (filepath, O_RDONLY | O_NONBLOCK, 0);
		g_free (filepath);
		if (fdesc < 0)
			continue;	//try with another one
		struct stat sb;
		ssize_t n_read = -1;
		if (fstat (fdesc, &sb) == 0 && S_ISREG (sb.st_mode))
			n_read = e2_fs_read (fdesc, buffer, buffersize E2_ERR_NONE());
		e2_fs_safeclose (fdesc);
		if (n_read > 0)
		{
			//repeat a content which is shorter than the buffer
			for (i = n_read; i < buffersize; i++)
				buffer[i] = buffer[i - n_read];
			return;
		}
	}

	for (i = 0; i < buffersize; i++)
		buffer[i] = (guchar) g_random_int_range (0, 256);
}
/**
@brief overwrite the content of file @a localpath
Any error message here expects BGL to be open
@param localpath absolute path of item to be processed, localised string

@return TRUE if the process was completed, otherwise errno is set
*/
static gboolean _e2p_shred_flush_file (VPATH *localpath)
{
	struct stat sb;
	E2_ERR_DECLARE
	//open file for writing without truncation
	gint fdesc = e2_fs_safeopen (VPCSTR (localpath), O_WRONLY | O_NONBLOCK, 0);
	if (fdesc < 0 && errno == EACCES
		//deleting it was confirmed, so its own permissions don't matter
		&& e2_fs_lstat (localpath, &sb E2_ERR_NONE()) == 0 && S_ISREG (sb.st_mode)
		&& e2_fs_chmod (localpath, (sb.st_mode & ALLPERMS) | S_IWUSR E2_ERR_NONE()) == 0)
			fdesc = e2_fs_safeopen (VPCSTR (localpath), O_WRONLY | O_NONBLOCK, 0);
	gint err;	//the reason of a failure
	if (fdesc < 0 || fstat (fdesc, &sb))
	{
		err = errno;
#ifdef E2_VFS
		e2_fs_set_error_from_errno (&E2_ERR_NAME);
#endif
		e2_fs_error_local (_("Cannot open '%s' for writing"), localpath E2_ERR_MSGL());
		E2_ERR_CLEAR
		if (fdesc >= 0)
			e2_fs_safeclose (fdesc);
		errno = err;
		return FALSE;
	}

	gboolean retval = TRUE;
	E2P_ShredSource source;
	const gsize buffersize = 256 * 1024;
	guchar *buffer = g_malloc (buffersize);
	csize_t remaining = (csize_t) sb.st_size;
	_e2p_shred_get_source (&source);

	while (remaining > 0)
	{
		gsize size = MIN (remaining, buffersize);
		_e2p_shred_fill_buffer (&source, buffer, size);
		if (e2_fs_write (fdesc, buffer, size E2_ERR_PTR()) < 0)
		{
			retval = FALSE;
			break;
		}
		remaining -= size;
	}
	if (retval)
	{
		//hide the size too, and what's left at the end of the last block
		//any failure (e.g. there's no space) doesn't matter
		gsize blocksize = CLAMP (sb.st_blksize, 512, 4096);
		gsize extra = (blocksize - sb.st_size % blocksize) % blocksize;
		if (extra > 0)
		{
			_e2p_shred_fill_buffer (&source, buffer, extra);
			e2_fs_write (fdesc, buffer, extra E2_ERR_NONE());
		}
		//this must reach the device before the file is deleted, or else it
		//might never be written
		retval = (e2_fs_writeflush (fdesc) == 0);
	}
	err = errno;
	if (!retval)
	{
#ifdef E2_VFS
		e2_fs_set_error_from_errno (&E2_ERR_NAME);
#endif
		e2_fs_error_local (_("Error writing file %s"), localpath E2_ERR_MSGL());
		E2_ERR_CLEAR
	}

	_e2p_shred_clear_source (&source);
	g_free (buffer);
	e2_fs_safeclose (fdesc);
	errno = err;
	return retval;
}
/**
@brief obfuscate and delete anything except a directory with contents
The content of a file is replaced before that. The target of a link remains
as it is.
@param localpath absolute path of item to be processed, localised string
@param mode type and permissions of the item, as found by lstat()

@return TRUE if wipe is completed
*/
static gboolean _e2p_shred_item (VPATH *localpath, mode_t mode E2_ERR_ARG())
{
	if (S_ISREG (mode) && !_e2p_shred_flush_file (localpath))
		return FALSE;
	if (S_ISLNK (mode))
	{
		//links can't be changed, only replaced
		if (e2_fs_unlink (localpath E2_ERR_SAMEARG()))
			return FALSE;
		gchar *target = g_strdup_printf ("../../%08x", g_random_int ());
#ifdef E2_VFS
		VPATH tdata = { target, localpath->spacedata };
		gint res = e2_fs_symlink (&tdata, localpath E2_ERR_NONE());
#else
		gint res = e2_fs_symlink (target, localpath);
#endif
		g_free (target);
		if (res != 0)
			return TRUE;	//it's gone anyway
	}
	return _e2p_shred_hide_item (localpath, mode E2_ERR_SAMEARG());
}
/**
@brief delete item as part of recursive directory delete
This is a callback for the treewalk function
Everything possible is deleted, even after a failure
Error messages here expect BGL open
@param localpath absolute path of item reported by the walker, localised string
@param statptr pointer to struct stat with data about @a localpath
@param status code from the walker, indicating what type of report it is
@param user_data pointer to store for TRUE when anything fails

@return E2TW_CONTINUE, maybe with other flags for a directory
*/
static E2_TwResult _e2p_twcb_shred (VPATH *localpath,
	const struct stat *statptr, E2_TwStatus status, gpointer user_data)
{
	gboolean *failed = (gboolean *) user_data;
	E2_TwResult retval = E2TW_CONTINUE;
	struct stat sb;
	E2_ERR_DECLARE

	switch (status)
	{
		case E2TW_DRR:
			retval = E2TW_DRKEEP;	//no need for walker to revert mode
		case E2TW_D:	//directory
			if (e2_fs_tw_adjust_dirmode (localpath, statptr, (W_OK | X_OK)) != 0)
				return retval;	//delete the directory after its contents, at DP
			//failed to set W and/or X perm, can't process any item in the dir
			//no DP report after skip, so try to delete the dir, probably fails
			retval |= E2TW_SKIPSUB;
			break;
		default:
			break;
	}

	//the walker's data may be undefined, or from before the content was processed
	if (e2_fs_lstat (localpath, &sb E2_ERR_PTR())
		|| !_e2p_shred_item (localpath, sb.st_mode E2_ERR_PTR()))
	{
		*failed = TRUE;
		e2_fs_error_local (_("Cannot delete %s"), localpath E2_ERR_MSGL());
		E2_ERR_CLEAR
	}
	return retval;
}
/**
@brief delete item @a itempath
When applied to a link, that is NOT traversed, so if it is a link
to a directory (which requires a recursive delete) that dir
will be untouched (unless/until processed in its own right, anyway).
For dirs, errors other than ENOTEMPTY return FALSE.
Not-empty dirs trigger a recursive delete, bottom-up,
again, no link traverses (dir's in the same tree will be processed
at some stage, in their own right)
No error processing other than ENOTEMPTY (OK?)
Assumes BGL is open
CHECKME always return TRUE so the process tries to continue?

@param localpath localised string, relative path of item to delete

@return TRUE if succeeds
*/
static gboolean _e2p_backend_shred (VPATH *localpath E2_ERR_ARG())
{
	if (e2_fs_mount_is_mountpoint (localpath))
		return FALSE;
	//decide whether or not item is a dir, not looking through links
	struct stat statbuf;
#ifdef E2_VFS
	gboolean retval;
#endif
	if (e2_fs_lstat (localpath, &statbuf E2_ERR_SAMEARG()))
	{
#ifdef E2_VFS
		retval = E2_ERR_PIS (ENOENT);	//ok if nothing to delete, otherwise error
		if (retval)
		{
			E2_ERR_PCLEAR
		}
		return retval;
#else
		return (E2_ERR_PIS (ENOENT));	//ok if nothing to delete, otherwise error
#endif
	}
	if (S_ISDIR (statbuf.st_mode))
	{	//dir, recursively delete its contents
		gboolean failed = FALSE;
		//no link follow, depth-first
		return (e2_fs_tw (localpath, _e2p_twcb_shred, &failed, -1,
			E2TW_PHYS E2_ERR_SAMEARG()) && !failed);
	}
	return _e2p_shred_item (localpath, statbuf.st_mode E2_ERR_SAMEARG());
}

/**
@brief delete item @a localpath
@param localpath data ibncluding localised string, absolute path of item to delete
@return TRUE if delete succeeds
*/
static gboolean _e2p_dowipe (VPATH *localpath)
{
	E2_ERR_DECLARE
	if (_e2p_backend_shred (localpath E2_ERR_PTR()))
		return TRUE;

	e2_fs_error_local (_("Failed to remove %s"), localpath E2_ERR_MSGL());
	E2_ERR_CLEAR
	return FALSE;
}

/**
@brief delete selected items in the active pane

Confirmation is sought, if that option is enabled
The actual operation is performed by a separate back-end function

@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE if task completed successfully, else FALSE
*/
static gboolean _e2p_shred (gpointer from, E2_ActionRuntime *art)
{
	return (e2_task_enqueue_task (E2_TASK_DELETE, art, from,
		_e2p_shredQ, e2_task_refresh_lists));
}
static gboolean _e2p_shredQ (E2_ActionTaskData *qed)
{
	printd (DEBUG, "plugin: wipe");
	gboolean success, retval = TRUE;
	GPtrArray *names = qed->names;
	gchar *curr_local = qed->currdir;
#ifdef E2_VFS
	VPATH sdata = { NULL, qed->currspace };
#endif
	GString *src = g_string_sized_new (NAME_MAX);

	guint count;
	E2_SelectedItemInfo **iterator = (E2_SelectedItemInfo **) names->pdata;
	gboolean check = e2_option_bool_get ("confirm-delete");
	gboolean multisrc =  (check) ? names->len > 1 : FALSE;
	gint horz = -1, vert = -1;	//1st dialog at default position

	e2_filestore_disable_refresh ();  //avoid pauses in the delete process
	e2_task_advise ();

	for (count = 0; count < names->len; count++, iterator++)
	{
		gboolean permitted;

		//".." entries filtered when names compiled
		g_string_printf (src, "%s%s", curr_local, (*iterator)->filename);
		//check if we have permission to delete this item
		//this tests _all_ W permissions, access() is not so sophisticated ...
		//FIXME for a dir, also need X and R to process any contents
#ifdef E2_VFS
		sdata.path = src->str;
		permitted = e2_fs_check_write_permission (&sdata E2_ERR_NONE());
#else
		permitted = e2_fs_check_write_permission (src->str E2_ERR_NONE());
#endif
		if (check)
		{
			*qed->status = E2_TASK_PAUSED;
			//filelist refreshing is enabled downstream, while waiting for user input
			DialogButtons result = e2_dialog_delete_check (
#ifdef E2_VFS
			&sdata,
#else
			src->str,
#endif
			multisrc, permitted, &horz, &vert);
			*qed->status = E2_TASK_RUNNING;

			switch (result)
			{
				case YES_TO_ALL:
					check = FALSE;
				case OK:
					success = _e2p_dowipe
#ifdef E2_VFS
					(&sdata);
#else
					(src->str);
#endif
					retval = retval && success;
				case CANCEL:
					break;
//				case NO_TO_ALL:
				default:
					result = NO_TO_ALL;
					break;
			}
			if (result == NO_TO_ALL)
				break;
		}
		else  //no confirmation
		{
			success = _e2p_dowipe
#ifdef E2_VFS
				(&sdata);
#else
				(src->str);
#endif
			retval = retval && success;
		}
	}
	g_string_free (src, TRUE);
	e2_window_clear_status_message ();
	e2_filestore_enable_refresh ();

	return retval;
}

/**
@brief plugin initialization function, called by main program

@param mode flags enumerating what sort of init to perform

@return Plugin*, with refcount 1 if @a mode included runtime setup and that succeeded
*/
Plugin *init_plugin (E2PInit mode)
{
	PLUGINIT_ONEACTION_SIMPLE (_A(6),_("shred"),_e2p_shred,
		_("_Shred"),
		_("Thoroughly delete selected items"),
		"plugin-"ANAME E2ICONTB)
}
/**
@brief cleanup transient things for this plugin

@param p pointer to data struct for the plugin

@return TRUE if all cleanups were completed
*/
gboolean clean_plugin (Plugin *p)
{
	PLUGIN_CLEAR_ACTIONS (p)
	return ret;
}
