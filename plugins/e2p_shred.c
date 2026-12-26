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

#include <string.h>

#include "e2_plugins.h"
#include "e2_dialog.h"
#include "e2_task.h"
#include "e2_fs.h"
#include "e2_filestore.h"

//signature component, must match 'core' of this file name and likewise for corresponding icon file name
#define ANAME "shred"

static PluginIface iface;

static gboolean _e2p_shredQ (E2_ActionTaskData *qed);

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
		|| !e2_task_backend_wipe (localpath, sb.st_mode E2_ERR_PTR()))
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
	return e2_task_backend_wipe (localpath, statbuf.st_mode E2_ERR_SAMEARG());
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
