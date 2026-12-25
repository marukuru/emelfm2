/* $Id: e2p_dircmp.c 2978 2013-11-30 02:56:32Z tpgww $

Portions copyright (C) 2006-2017 tooar <tooar@emelfm2.net>

This file is part of emelFM2.
emelFM2 is free software; you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 3, or (at your option)
any later version.

emelFM2 is distributed in the hope that it will be useful, but
WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with emelFM2; see the file GPL. If not, see http://www.gnu.org/licenses.
*/

/**
@file plugins/e2p_dircmp.c
@brief plugin for showing differences between the contents of active and inactive directories
*/

#include "emelfm2.h"
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include "e2_plugins.h"
#include "e2_fileview.h"
#include "e2_filestore.h"
#include "e2_task.h"

//signature component, must match 'core' of this file name and likewise for corresponding icon file name
#define ANAME "dircmp"

static PluginIface iface;

typedef struct _E2_CmpData
{
#ifdef E2_VFS
	GError **operr;
	PlaceInfo *otherspace;
#endif
	gint oldroot_len;
	gchar *newroot;
} E2_CmpData;

typedef struct _E2_CmpJob
{
	ViewInfo *view;	//the active pane when the comparison was started
	gchar *utfdir;	//the directory shown there then, UTF-8
	gchar *localdir;	//same, localised string
	gchar *otherdir;	//the directory in the other pane, localised string
	GPtrArray *names;	//localised names of the items to compare
#ifdef E2_VFS
	PlaceInfo *space;
	PlaceInfo *otherspace;
#endif
} E2_CmpJob;

/**
@brief open regular file @a localpath for reading
Any error message here expects BGL to be open
@param localpath localised string, absolute path of item to read

@return file descriptor, < 0 after an error
*/
static gint _e2p_diff_open (VPATH *localpath)
{
	gint fdesc = -1;
	E2_ERR_DECLARE
#if defined(__USE_GNU) && defined(O_NOATIME)
	//this is permitted for the owner only
	fdesc = e2_fs_safeopen (VPCSTR (localpath), O_RDONLY | O_NOATIME, 0);
	if (fdesc < 0)
#endif
		fdesc = e2_fs_safeopen (VPCSTR (localpath), O_RDONLY, 0);
	if (fdesc < 0)
	{
#ifdef E2_VFS
		e2_fs_set_error_from_errno (&E2_ERR_NAME);
#endif
		e2_fs_error_local (_("Cannot open '%s' for reading"), localpath E2_ERR_MSGL());
		E2_ERR_CLEAR
	}
	return fdesc;
}
/**
@brief determine whether the content of two regular files is the same
Uses file descriptors, which means files must be real, local
Any error message here expects BGL to be open
@param localpath absolute path of file to be compared, localised string
@param localotherpath absolute path of file to be compared, localised string

@return TRUE if the content is the same, FALSE if it isn't or can't be read
*/
static gboolean _e2p_diff_content (VPATH *localpath, VPATH *localotherpath)
{
	gboolean retval = FALSE;
	guchar buffer1 [32768], buffer2 [32768];
	gint fdesc1, fdesc2;
	E2_ERR_DECLARE

	if ((fdesc1 = _e2p_diff_open (localpath)) < 0)
		return FALSE;
	if ((fdesc2 = _e2p_diff_open (localotherpath)) < 0)
	{
		close (fdesc1);
		return FALSE;
	}

	while (TRUE)
	{
		//less than the size of the buffer is read only at the end of the file
		ssize_t count1 = e2_fs_read (fdesc1, buffer1, sizeof (buffer1) E2_ERR_PTR());
		if (count1 < 0)
		{
			e2_fs_error_local (_("Error reading file %s"), localpath E2_ERR_MSGL());
			E2_ERR_CLEAR
			break;
		}
		ssize_t count2 = e2_fs_read (fdesc2, buffer2, sizeof (buffer2) E2_ERR_PTR());
		if (count2 < 0)
		{
			e2_fs_error_local (_("Error reading file %s"), localotherpath E2_ERR_MSGL());
			E2_ERR_CLEAR
			break;
		}
		if (count1 != count2 || memcmp (buffer1, buffer2, count1) != 0)
			break;
		if (count1 == 0)
		{
			retval = TRUE;
			break;
		}
	}

	close (fdesc1);
	close (fdesc2);
	return retval;
}
/**
@brief determine equality of non-dir items described by data in @a data
BGL is expected to be open/off
@param localpath absolute path of non-directory item to be compared, localised string
@param statptr pointer to info from lstat() for @a localpath
@param localotherpath absolute path of item to be compared, localised string

@return TRUE if the items are equal, (also FALSE after path error)
*/
static gboolean _e2p_diff1 (VPATH *localpath, const struct stat *statptr,
	VPATH *localotherpath)
{
	struct stat othersb;

	if (e2_fs_lstat (localotherpath, &othersb E2_ERR_NONE()))
		return FALSE;	//lstat() failed, assume this means we can't find a match
	if ((statptr->st_mode & S_IFMT) != (othersb.st_mode & S_IFMT))
		return FALSE;	//unequal type = quick check
	if (S_ISCHR (othersb.st_mode) || S_ISBLK (othersb.st_mode))
		return (statptr->st_rdev == othersb.st_rdev);
	if (statptr->st_size != othersb.st_size)
		return FALSE;	//unequal size = quick check
	if (S_ISREG (othersb.st_mode))
		return (othersb.st_size == 0 || _e2p_diff_content (localpath, localotherpath));
	if (S_ISLNK (othersb.st_mode))
	{	//check for equality of link targets
		gchar target1 [PATH_MAX], target2 [PATH_MAX];
		gint len1 = e2_fs_readlink (localpath, target1, sizeof (target1) E2_ERR_NONE());
		gint len2 = e2_fs_readlink (localotherpath, target2, sizeof (target2) E2_ERR_NONE());
		return (len1 > 0 && len1 == len2 && memcmp (target1, target2, len1) == 0);
	}
	//other types (various types of special file) must be equal
	return TRUE;
}
/**
@brief helper function for checking directories item-count
This is a callback for a treewalk function.
Each dir should bump @a count by 2 more than the no. of items (due to the
DP or DRR and DP reports).
@param local_name path of item reported by the walker, localised string
@param statbuf pointer to struct stat with data about @a local_name
@param status code from the walker, indicating what type of item is being reported
@param count pointer to store for items count
@return E2TW_CONTINUE always
*/
static E2_TwResult _e2p_diff_count_twcb (VPATH *local_name,
	const struct stat *statbuf, E2_TwStatus status, guint *count)
{
	(*count)++;
	return E2TW_CONTINUE;
}
/**
@brief determine equality of dir items described by data in @a data
@param data ptr to data struct for items to be compared
This is a callback for a treewalk function
Error message expects BGL to be open/off
@param localpath absolute path of item reported by the walker, localised string
@param statbuf pointer to struct stat with data about @a localpath
@param status code from the walker, indicating what type of report it is
@param twdata pointer to tw data struct

@return E2TW_CONTINUE when items match, E2TW_STOP when they don't or can't decide
*/
static E2_TwResult _e2p_diff_twcb (VPATH *localpath,
	const struct stat *statptr, E2_TwStatus status, E2_CmpData *twdata)
{
	gchar *localotherpath;
	E2_TwResult retval = E2TW_STOP;
#ifdef E2_VFS
	VPATH ddata;
#endif

	switch (status)
	{
		case E2TW_F:	//not directory or link
		case E2TW_SL:	//symbolic link
		case E2TW_SLN:	//symbolic link naming non-existing file
			localotherpath = e2_utils_strcat (twdata->newroot,
				(gchar *)localpath + twdata->oldroot_len);
#ifdef E2_VFS
			ddata.path = localotherpath;
			ddata.spacedata = twdata->otherspace;
			if (_e2p_diff1 (localpath, statptr, &ddata))
#else
			if (_e2p_diff1 (localpath, statptr, localotherpath))
#endif
				retval = E2TW_CONTINUE;
			g_free (localotherpath);
			break;
		case E2TW_D:	//directory
		case E2TW_DRR:	//directory now readable
		{
			struct stat othrstatbuf;
			localotherpath = e2_utils_strcat (twdata->newroot,
				(gchar *)localpath + twdata->oldroot_len);
#ifdef E2_VFS
			ddata.path = localotherpath;
			ddata.spacedata = twdata->otherspace;
			if (e2_fs_lstat (&ddata, &othrstatbuf E2_ERR_NONE())
#else
			if (e2_fs_lstat (localotherpath, &othrstatbuf E2_ERR_NONE())
#endif
				|| !S_ISDIR (othrstatbuf.st_mode))
			{
				g_free (localotherpath);
				break;
			}
			//maybe there are more items in the other dir, or if this dir is empty
			//there will be no other check that the other even exists
			guint count = 0;
			e2_fs_tw (localpath, _e2p_diff_count_twcb, &count, 1,
				E2TW_XQT | E2TW_PHYS E2_ERR_NONE());
			guint count2 = 0;
#ifdef E2_VFS
			e2_fs_tw (&ddata, _e2p_diff_count_twcb, &count2, 1,
#else
			e2_fs_tw (localotherpath, _e2p_diff_count_twcb, &count2, 1,
#endif
				E2TW_XQT | E2TW_PHYS E2_ERR_NONE());
			g_free (localotherpath);
			if (count != count2)
				break;
		}
		case E2TW_DP:	//directory, finished
			retval = E2TW_CONTINUE;	//effectively ignore these
			break;
//		case E2TW_DL:	//directory, not opened due to tree-depth limit
//		case E2TW_DM:	//directory, not opened due to different file system
//		case E2TW_DNR:	//unreadable directory (for which, error is reported upstream)
//		case E2TW_NS:	//un-statable item (for which, error is reported upstream)
		default:
			break;
	}
	return retval;
}
/**
@brief determine whether an item is the same in both directories
Error messages expect BGL to be open/off
@param job pointer to data about the comparison
@param name localised name of the item

@return TRUE if they're the same
*/
static gboolean _e2p_diff_item (E2_CmpJob *job, const gchar *name)
{
	gboolean matched = FALSE;
	struct stat sb, othersb;
	gchar *path = e2_utils_strcat (job->localdir, name);
	gchar *otherpath = e2_utils_strcat (job->otherdir, name);
#ifdef E2_VFS
	VPATH sdata = { path, job->space };
	VPATH ddata = { otherpath, job->otherspace };
	VPATH *item = &sdata, *other = &ddata;
#else
	gchar *item = path, *other = otherpath;
#endif
	if (!e2_fs_lstat (item, &sb E2_ERR_NONE())
		&& !e2_fs_lstat (other, &othersb E2_ERR_NONE()))
	{
		if (S_ISDIR (sb.st_mode) && S_ISDIR (othersb.st_mode))
		{
			E2_CmpData data;
			data.oldroot_len = strlen (path);
			data.newroot = otherpath;
#ifdef E2_VFS
			data.operr = NULL;	//or something ...
			data.otherspace = job->otherspace;
#endif
			matched = e2_fs_tw (item, _e2p_diff_twcb, &data, -1, E2TW_PHYS E2_ERR_NONE());
		}
		else	//a mixture of dir and non-dir doesn't match
			matched = _e2p_diff1 (item, &sb, other);
	}
	g_free (path);
	g_free (otherpath);
	return matched;
}
/**
@brief thread function to check for items which are the same in both directories,
and to select them
BGL will be open
@param job pointer to data about the comparison, which is cleared here

@return NULL
*/
static gpointer _e2p_diff_all (E2_CmpJob *job)
{
	guint i;
	GHashTable *matches = g_hash_table_new (g_str_hash, g_str_equal);
	for (i = 0; i < job->names->len; i++)
	{
		gchar *name = g_ptr_array_index (job->names, i);
		if (_e2p_diff_item (job, name))
			g_hash_table_insert (matches, name, name);
	}

	CLOSEBGL
	//maybe another directory is shown by now
	if (!strcmp (job->view->dir, job->utfdir))
	{
		GtkTreeIter iter;
		GtkTreeModel *model = job->view->model;
		GtkTreeSelection *sel = job->view->selection;
		gtk_tree_selection_unselect_all (sel);	//start with clean slate
		if (gtk_tree_model_get_iter_first (model, &iter))
		{
			do
			{
				FileInfo *info;
				gtk_tree_model_get (model, &iter, FINFO, &info, -1);
				if (info != NULL && g_hash_table_lookup (matches, info->filename) != NULL)
					gtk_tree_selection_select_iter (sel, &iter);
			} while (gtk_tree_model_iter_next (model, &iter));
		}
	}
	e2_window_set_cursor (GDK_LEFT_PTR);
	OPENBGL

	g_hash_table_destroy (matches);
	g_ptr_array_foreach (job->names, (GFunc) g_free, NULL);
	g_ptr_array_free (job->names, TRUE);
	g_free (job->utfdir);
	g_free (job->localdir);
	g_free (job->otherdir);
	DEALLOCATE (E2_CmpJob, job);
	return NULL;
}

/**
@brief directory-comparison plugin action
This creates a thread to check the items in the active pane for matches

@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE if there's anything to compare
*/
static gboolean _e2p_diff (gpointer from, E2_ActionRuntime *art)
{
	GtkTreeIter iter;
	GtkTreeModel *model;
	E2_CmpJob *job;

	e2_filestore_disable_refresh ();
	WAIT_FOR_REFRESH(curr_view)
	model = curr_view->model;
	if (!gtk_tree_model_get_iter_first (model, &iter))
	{
		e2_filestore_enable_refresh ();
		return FALSE;
	}
	job = ALLOCATE (E2_CmpJob);
	CHECKALLOCATEDWARN (job, e2_filestore_enable_refresh ();return FALSE;)
	job->view = curr_view;
	job->utfdir = g_strdup (curr_view->dir);
	job->localdir = D_FILENAME_TO_LOCALE (curr_view->dir);
	job->otherdir = D_FILENAME_TO_LOCALE (other_view->dir);
#ifdef E2_VFS
	job->space = curr_view->spacedata;
	job->otherspace = other_view->spacedata;
#endif
	job->names = g_ptr_array_new ();
	do
	{
		FileInfo *info;
		gtk_tree_model_get (model, &iter, FINFO, &info, -1);
		//the user may have chosen to have the ".." item in the list
		if (info != NULL && strcmp (info->filename, "..") != 0)
			g_ptr_array_add (job->names, g_strdup (info->filename));
	} while (gtk_tree_model_iter_next (model, &iter));
	e2_filestore_enable_refresh ();

	e2_window_set_cursor (GDK_WATCH);
#ifdef USE_GLIB2_32
	g_thread_unref (g_thread_new ("", (GThreadFunc)_e2p_diff_all, job));
#else
	g_thread_create ((GThreadFunc)_e2p_diff_all, job, FALSE, NULL);
#endif
	return TRUE;
}

/**
@brief plugin initialization function, called by main program

@param mode flags enumerating what sort of init to perform

@return Plugin*, with refcount 1 if @a mode included runtime setup and that succeeded
*/
Plugin *init_plugin (E2PInit mode)
{
	PLUGINIT_ONEACTION_SIMPLE (_A(14),_("compare"),_e2p_diff,
		_("C_ompare"),
		_("Select active-pane items which are duplicated in the other pane"),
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
