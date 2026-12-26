/* $Id: e2_task_backend.c 3044 2014-02-08 07:11:47Z tpgww $

Copyright (C) 2005-2017 tooar <tooar@emelfm2.net>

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
@file src/e2_task_backend.c
@brief task backend functions

This file contains functions used to handle different file operations
like copying, deleting, symlinking, etc.
The 'public' functions are all named like e2_task_<...>_backend ()
They return TRUE on successful completion
Private functions are named like _e2_task_backend_<...> ()
These functions are thread-safe, when E2_TREEWALK is defind
*/

#include "e2_task.h"
#include "e2_task_progress.h"
#include "e2_command_quoting.h"
#include <fcntl.h>
#include <string.h>
#include <pthread.h>
#include "e2_filetype.h"
#include "e2_filestore.h"
#include "e2_dialog.h"

//try to use acl-plugin functionality (if available) to replicate item permissions when copying
#define ACL_PERMS
//a (*plugin-func) (const gchar*, const struct stat *, const gchar *), for
//preserving acl's when copying (actually, _e2p_acl_copyacls())
//some fanciness-hacks used to avoid a mutex lock/unlock each time this func is used
//only used when acl-plugin is loaded, static variable is ok
gpointer copyaclfunc = NULL;

/**
@brief store operation-specific flags in @a data
@param optype enum for the type of operation being performed
@param opmode mode flags to be used in the operation
@param data pointer to data struct
@return
*/
static void _e2_task_backend_parse_mode (E2_ChmodType optype, mode_t opmode,
	E2_ChmodData *data)
{
	switch (optype)
	{
		case E2_CHMOD_SET:
			data->clearmask = ~ALLPERMS; //clear everything
			data->setmask = opmode;
			break;
		case E2_CHMOD_ADD:
			data->clearmask = ALLPERMS; //clear nothing
			data->setmask = opmode;
			break;
		case E2_CHMOD_REM:
			data->clearmask = ~opmode;
			data->setmask = 0;
			break;
		default:	//should never happen
			printd (DEBUG, "Ignoring bad mode string for chmod");
			data->clearmask = ALLPERMS;
			data->setmask = 0;
			break;
	}
}
/**
@brief set permissions of item @a path to @a mode
This is used when changing a single item, or recursively changing items.
Possible errors:
Name errors - see _e2_task_nftwfunc_delete documentation
 *ENOENT
 The named file doesn't exist.
 *EPERM
 This process does not have permission to change the access permissions
of this file. Only the file's owner (as judged by the effective user ID of the process)
or a privileged user can change them.
 *EROFS
 The file resides on a read-only file system.
 *EFTYPE
mode has the S_ISVTX ("sticky") bit set, and the named file is not a directory.

@param localpath data including localised string, absolute path of item to be processed
@param mode mode_t to be set
@return TRUE if succeeds
*/
static gboolean _e2_task_backend_chmod1 (VPATH *localpath, mode_t mode E2_ERR_ARG())
{
	E2_ERR_BACKUP (localerr);

	if (e2_fs_chmod (localpath, mode E2_ERR_SAMEARG())
		&& E2_ERR_PISNOT (ENOENT))	//CHECKME any other errors to ignore ??
	{
		e2_fs_error_local (_("Cannot change permissions of %s"), localpath E2_ERR_MSGC());
		E2_ERR_CLEARBACKUP (localerr);
		return FALSE;
	}
	E2_ERR_CLEARBACKUP (localerr);
	return TRUE;
}
/**
@brief callback function for recursive directory chmods

Tree is being walked breadth-first, not physical.
Dirs are made accessible and writable if not already so and it's permitted,
dirs are added to a list to be processed after all the tree has been traversed,
other items are changed as requested (if possible)
Error messages expect BGL open
@param localpath absolute path of item to change, localised string
@param statptr pointer to struct stat with info about @a localpath
@param status code from the walker, indicating what type of report it is
@param user_data pointer to user-specified data

@return E2TW_CONTINUE if succeeds, others as appropriate
*/
static E2_TwResult _e2_task_twcb_chmod (VPATH *localpath,
	const struct stat *statptr, E2_TwStatus status, E2_ChmodData *user_data)
{
	E2_TwResult retval = E2TW_CONTINUE;	//default error code = none
	E2_ERR_DECLARE

	switch (status)
	{
		mode_t mode, newmode;
		E2_DirEnt *dirfix;
		GList *member;

		case E2TW_DP:	//dir completed
			//change/revert dir permissions, cleanup
			for (member = g_list_last (user_data->dirdata); member != NULL; member = member->prev)
			{
				dirfix = member->data;
				if (dirfix != NULL)
				{
					if (!strcmp (dirfix->path, localpath))
					{
						//try to set new or original mode
						if (!_e2_task_backend_chmod1 (localpath, dirfix->mode E2_ERR_PTR()))
							retval = E2TW_FIXME;
						g_free (dirfix->path);
						DEALLOCATE (E2_DirEnt, dirfix);
						user_data->dirdata = g_list_delete_link (user_data->dirdata, member);
						break;
					}
				}
//				else //should never happen CHECKME ok when walking list ?
//					user_data->dirdata = g_list_delete_link (user_data->dirdata, member);
			}
			break;
		case E2TW_DRR:	//directory now readable
			if (user_data->scope & E2_RECURSE_DIRS)
				retval |= E2TW_DRKEEP;	//no permission reversion in walker
		case E2TW_D:
			//ensure dir is writable, if we can
			if (e2_fs_tw_adjust_dirmode (localpath, statptr, (W_OK | X_OK)) == 0)
			{
				if (user_data->scope & E2_RECURSE_DIRS)
				{
					//failed to set missing W and/or X perm
					//take a shot at doing the change, anyhow, probably fails
					mode = ((statptr->st_mode & user_data->clearmask) | user_data->setmask) & ALLPERMS;
					e2_fs_chmod (localpath, mode E2_ERR_NONE());
					//FIXME warn user about failure
					retval |= E2TW_SKIPSUB;	//don't try to do any descendant
				}
			}
			else	//dir can be processed
			{
				//add this dir to list of items to chmod afterwards
				dirfix = ALLOCATE (E2_DirEnt);
				CHECKALLOCATEDWARNT (dirfix, retval=E2TW_STOP;break;)
				dirfix->path = g_strdup (VPSTR(localpath));
				if (user_data->scope & E2_RECURSE_DIRS)
					dirfix->mode = ((statptr->st_mode & user_data->clearmask)
					| user_data->setmask) & ALLPERMS;
				else
					dirfix->mode = statptr->st_mode & ALLPERMS;	//want to restore the original value
				user_data->dirdata = g_list_append (user_data->dirdata, dirfix);
			}
			break;
		case E2TW_DM:	//dir not opened (reported upstream)
		case E2TW_DL:	//ditto
		case E2TW_DNR:	//unreadable directory (for which, error is reported upstream)
			if (user_data->scope & E2_RECURSE_DIRS)
			{
				//chmod for this will probably fail, but try anyhow
//				mode = statptr->st_mode;
				//ensure dir is writable, if we can
				//we don't need X permission to handle these
				newmode = e2_fs_tw_adjust_dirmode (localpath, statptr, W_OK);
				mode = ((statptr->st_mode & user_data->clearmask) | user_data->setmask) & ALLPERMS;
				if (newmode == 0)
				{
					//take a shot at doing the change, anyhow, probably fails
					e2_fs_chmod (localpath, mode E2_ERR_NONE());
					//FIXME warn user about failure
					retval = E2TW_FIXME;
				}
				else	//dir can be processed
				{
					if (!_e2_task_backend_chmod1 (localpath, mode E2_ERR_PTR()))
						retval = E2TW_FIXME;
					//FIXME warn user about failure
				}
			}
			break;
		case E2TW_F:
			if (user_data->scope & E2_RECURSE_OTHER)
			{  //change mode now, if we can
//				mode = (statptr->st_mode & user_data->clearmask) | user_data->setmask;
//				if (S_ISREG (statptr->st_mode))
//					mode &= ALLPERMS;
				mode = ((statptr->st_mode & user_data->clearmask) | user_data->setmask) & ALLPERMS;
				if (!_e2_task_backend_chmod1 (localpath, mode E2_ERR_PTR()))
					retval = E2TW_FIXME;
			}
		case E2TW_SL:	//no mode changes for links
		case E2TW_SLN:
			break;
		case E2TW_NS:	//un-statable item (for which, error is reported upstream)
			retval = E2TW_FIXME;
			break;
		default:
			retval = E2TW_STOP;
			break;
	}

#ifdef E2_VFS
	if (user_data->operr != NULL && *(user_data->operr) == NULL)
		*(user_data->operr) = E2_ERR_NAME;
	else
		E2_ERR_CLEAR
#endif

	if (retval & E2TW_SKIPSUB)
		user_data->continued_after_problem = TRUE;
	if (retval & E2TW_FIXME)
	{
		user_data->continued_after_problem = TRUE;
		retval &= ~E2TW_FIXME;	//continue after bad item
	}
	return retval;
}
/**
@brief set owners of item @a path
This is used when changing a single item, or recursively changing items.
Possible errors:
Name errors - see _e2_task_nftwfunc_delete documentation
 *EPERM
 This process lacks permission to make the requested change.
 Only privileged users or the file's owner can change the file's group.
 On most file systems, only privileged users can change the file owner;
 some file systems allow you to change the owner if you are currently the owner.
 *EROFS
  The file is on a read-only file system.

@param localpath localised string, absolute path of item to be processed
@param statbuf pointer to a 'completed' stat struct for @a path
@param owner_id owner id to be set
@param group_id group id to be set

@return TRUE if succeeds
*/
static gboolean _e2_task_backend_chown1 (VPATH *localpath, struct stat *statbuf,
	uid_t owner_id, gid_t group_id E2_ERR_ARG())
{
	gint (*chown_func) () = (S_ISLNK (statbuf->st_mode)) ?
		e2_fs_lchown : e2_fs_chown;

	E2_ERR_BACKUP (localerr);

	if (chown_func (localpath, owner_id, group_id E2_ERR_SAMEARG())
		&& E2_ERR_PISNOT (ENOENT))	//don't care if the item is not there
	{
		e2_fs_error_local (_("Cannot change ownership of %s"), localpath E2_ERR_MSGC());
		E2_ERR_CLEARBACKUP (localerr);
		return FALSE;
	}
	E2_ERR_CLEARBACKUP (localerr);
	return TRUE;
}
/**
@brief helper function for recursive directory chowns
The tree is being scanned breadth-first, no link-through.
Dirs are made accessible if not already so and it's permitted,
dirs are added to a list to be processed after all the tree has
been traversed, other items are changed as requested (if possible)
Error messages expect BGL open
@param localpath absolute path of item to change, localised string
@param statptr pointer to struct stat with info about @a localpath
@param status code from the walker, indicating what type of report it is
@param user_data pointer to user-specified data

@return completion code: E2TW_CONTINUE if succeeds, others as appropriate
*/
static E2_TwResult _e2_task_twcb_chown (VPATH *localpath,
	const struct stat *statptr, E2_TwStatus status,  E2_ChownData *user_data)
{
	E2_TwResult retval = E2TW_CONTINUE;	//default error code = none
	E2_ERR_DECLARE

	switch (status)
	{
		mode_t mode, newmode;
		E2_DirEnt *dirfix;
		GList *member;

 		case E2TW_DP:	//dir completed
			//chown and revert dir's permissions, cleanup
			for (member = g_list_last (user_data->dirdata); member != NULL; member = member->prev)
			{
				dirfix = (E2_DirEnt *)member->data;
				if (dirfix != NULL)
				{
					if (!strcmp (dirfix->path, localpath))
					{
						if (!_e2_task_backend_chown1 (localpath, (struct stat *)statptr,
							user_data->new_uid, user_data->new_gid E2_ERR_PTR()))
								retval = E2TW_FIXME;
						else if (!_e2_task_backend_chmod1 (localpath,
								dirfix->mode E2_ERR_PTR()))
									retval = E2TW_FIXME;
						g_free (dirfix->path);
						DEALLOCATE (E2_DirEnt, dirfix);
						user_data->dirdata = g_list_delete_link (user_data->dirdata, member);
						break;
					}
				}
//				else //should never happen CHECKME ok when walking list ?
//					user_data->dirdata = g_list_delete_link (user_data->dirdata, member);
			}
			break;
		case E2TW_DRR:	//directory now readable
		case E2TW_D:
			//ensure dir is writable, if we can
			if (e2_fs_tw_adjust_dirmode (localpath, statptr, (W_OK | X_OK)) == 0)
			{
				//take a shot at doing the change, anyhow, probably fails
				_e2_task_backend_chown1 (localpath, (struct stat *) statptr,
					user_data->new_uid, user_data->new_gid E2_ERR_PTR());
				//FIXME warn user about failure
				retval = E2TW_SKIPSUB;	//don't try to do any descendant
			}
			else	//dir can be processed
			{
				//add this dir to list of items to chmod afterwards
				dirfix = ALLOCATE (E2_DirEnt);
				CHECKALLOCATEDWARNT (dirfix, retval=E2TW_STOP;break;)
				dirfix->path = g_strdup (VPSTR(localpath));
				dirfix->mode = statptr->st_mode & ALLPERMS;	//want to restore the original value
				user_data->dirdata = g_list_append (user_data->dirdata, dirfix);
			}
			break;
		case E2TW_DM:	//dir not opened (reported upstream)
		case E2TW_DL:	//ditto
		case E2TW_DNR:	//unreadable directory (for which, error is reported upstream)
						//touch for this will probably fail, but try anyhow
			mode = statptr->st_mode;
			//ensure dir is writable, if we can, don't need X permission
			newmode = e2_fs_tw_adjust_dirmode (localpath, statptr, W_OK);
			if (newmode == 0)
			{
				//take a shot at doing the change, anyhow, probably fails
				_e2_task_backend_chown1 (localpath, (struct stat *) statptr,
					user_data->new_uid, user_data->new_gid E2_ERR_PTR());
				//FIXME warn user about failure
				retval = E2TW_FIXME;
			}
			else	//dir can be processed
			{
				if (!_e2_task_backend_chown1 (localpath, (struct stat *) statptr,
					user_data->new_uid, user_data->new_gid E2_ERR_PTR()))
						retval = E2TW_FIXME;	//E2TW_STOP;	//prefer continue ??
				if (newmode != mode)
					e2_fs_chmod (localpath, mode & ALLPERMS E2_ERR_NONE());
			}
			break;
		case E2TW_F:
		case E2TW_SL:  //valid and invalid links
		case E2TW_SLN: //broken links (CHECKME not reported as E2TW_PHYS is used)
			if (!_e2_task_backend_chown1 (localpath, (struct stat *) statptr,
					user_data->new_uid, user_data->new_gid E2_ERR_PTR()))
				retval = E2TW_FIXME;	//E2TW_STOP;	//prefer continue ??
			break;
		case E2TW_NS:	//un-statable item (for which, error is reported upstream)
						//(note - this is a physical walk, no link-through problem here)
			retval = E2TW_FIXME;
			break;
		default:
			retval = E2TW_STOP;
			break;
	}

#ifdef E2_VFS
	if (user_data->operr != NULL && *(user_data->operr) == NULL)
		*(user_data->operr) = E2_ERR_NAME;
	else
		E2_ERR_CLEAR
#endif

	if (retval & E2TW_SKIPSUB)
		user_data->continued_after_problem = TRUE;
	if (retval & E2TW_FIXME)
	{
		user_data->continued_after_problem = TRUE;
		retval &= ~E2TW_FIXME;	//continue after bad item
	}
	return retval;
}
typedef struct _E2_DeleteData
{
#ifdef E2_VFS
	GError *error; //first member: E2TW_XERR treats user_data as a GError**
#endif
	gboolean failed; //retained across callbacks while deletion continues
} E2_DeleteData;

/**
@brief delete an item while retaining failures for the whole recursive operation
Continue after removal failures so other entries can still be deleted.
Downstream error messages expect BGL open.
@param localpath absolute path of item reported by the walker, localised string
@param statptr stat data, unavailable for E2TW_NS
@param status type of walker report
@param user_data operation-wide E2_DeleteData
@return continuation/skip flags for the walker, independently of removal success
*/
static E2_TwResult _e2_task_twcb_delete (VPATH *localpath,
	const struct stat *statptr, E2_TwStatus status, gpointer user_data)
{
	E2_DeleteData *data = user_data;
	E2_TwResult retval = E2TW_CONTINUE;
	E2_ERR_DECLARE

	switch (status)
	{
		case E2TW_DRR:
			retval = E2TW_DRKEEP; //no need for walker to revert mode
		case E2TW_D:
			if (e2_fs_tw_adjust_dirmode (localpath, statptr, (W_OK | X_OK)) != 0)
				return retval; //remove the directory after its children, at DP
			//No DP follows a skipped directory: try removing it now if empty.
			retval |= E2TW_SKIPSUB;
			break;
		case E2TW_DP:
		case E2TW_NS: //statptr may be uninitialized; attempt removal directly
			break;
		default:
			//A permission adjustment failure is harmless if removal succeeds.
			e2_fs_tw_adjust_dirmode (localpath, statptr, W_OK);
			break;
	}

	if (e2_fs_remove (localpath E2_ERR_PTR()) && E2_ERR_ISNOT (ENOENT))
	{
		data->failed = TRUE;
		e2_fs_error_local (_("Cannot delete %s"), localpath E2_ERR_MSGL());
#ifdef E2_VFS
		if (data->error == NULL)
		{
			data->error = E2_ERR_NAME;
			E2_ERR_NAME = NULL;
		}
#endif
	}
	//ENOENT means another operation already removed the item; it is not failure.
	E2_ERR_CLEAR
	return retval;
}
/**
@brief delete item @a itempath
This is for deleting any existing item that is to be replaced
as part of a copy, move, rename, link task.
It is called at the start of each of those tasks.
When applied to a link, that is NOT traversed, so if it is a link
to a directory (which requires a recursive delete) that dir
will be untouched (unless/until processed in its own right, anyway).
For dirs, errors other than ENOTEMPTY return FALSE.
Not-empty dirs trigger a recursive delete, bottom-up,
again, no link traverses (dir's in the same tree will be processed
at some stage, in their own right)
No error processing other than ENOTEMPTY (OK?)
Assumes BGL is open
@param localpath localised string, relative path of item to delete
@return TRUE if succeeds
*/
//CHECKME always return TRUE so the process tries to continue?
static gboolean _e2_task_backend_delete (VPATH *localpath E2_ERR_ARG())
{
	if (localpath == NULL || VPCSTR(localpath) == NULL)
		return FALSE;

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
	{	//dir
/*
		//subject to permission, make sure we can traverse the dir
		//this fails if there is not sufficient write permission to delete the dir's contents
		if (!(statbuf.st_mode & S_IXUSR))
		{
			mode_t thismode = (statbuf.st_mode | S_IXUSR | S_IWUSR) & ALLPERMS;
			if (!_e2_task_backend_chmod1 (localpath, thismode E2_ERR_SAMEARG()))
				return FALSE;
		}
		E2_ERR_CLEAR
		//try for simple deletion first
		if (! e2_fs_rmdir (localpath E2_ERR_SAMEARG()))
		{
			return TRUE;
		}
		else if (!(E2_ERR_PIS (ENOTEMPTY) || E2_ERR_PIS (EEXIST)))
		{
			return FALSE;	//error if failed for some reason other than not-empty
		}
		E2_ERR_CLEAR
*/
		E2_DeleteData data = { 0 };
		gboolean walked = e2_fs_tw (localpath, _e2_task_twcb_delete, &data, -1,
#ifdef E2_VFS
			E2TW_XERR |
#endif
			E2TW_PHYS E2_ERR_SAMEARG());
		//Traversal completion alone does not mean every removal succeeded.
		return walked && !data.failed;
	}
	else	//not dir
		//FIXME which errors to report and/or ignore
		return (!e2_fs_unlink (localpath E2_ERR_SAMEARG()));
}
/**
@brief show message about failure to rename an item
@param src localised path of the item
@param dest localised path which the item should have got
@return
*/
static void _e2_task_backend_rename_error (VPATH *src, VPATH *dest E2_ERR_ARG())
{
	gint err = errno;	//conversions may change it
	gchar *utf = F_DISPLAYNAME_FROM_LOCALE (VPSTR(src));
	gchar *utf2 = F_DISPLAYNAME_FROM_LOCALE (VPSTR(dest));
	gchar *msg = g_strdup_printf (_("Cannot rename %s to %s"), utf, utf2);
	errno = err;
	e2_fs_error (msg E2_ERR_MSGC());
	F_FREE (utf, VPSTR(src));
	F_FREE (utf2, VPSTR(dest));
	g_free (msg);
}
/**
@brief replace existing item @a dest by @a replace, with error message if not possible
The existing item is not deleted before the other one is in its place, so if this
fails, both items are as they were before.
Assumes BGL is open
@param dest localised path of item to be replaced
@param replace localised path of the item to be put there, in the same directory
@return TRUE if the replacement was completed
*/
static gboolean _e2_task_backend_overwrite (VPATH *dest, VPATH *replace)
{
	E2_ERR_DECLARE
	if (!e2_fs_rename (replace, dest E2_ERR_PTR()))
	{
		//nothing was done if both are names of the same file
		struct stat sb, sb2;
		if (!e2_fs_lstat (replace, &sb E2_ERR_NONE())
			&& !e2_fs_lstat (dest, &sb2 E2_ERR_NONE())
			&& sb.st_ino == sb2.st_ino && sb.st_dev == sb2.st_dev)
				e2_fs_unlink (replace E2_ERR_NONE());
		return TRUE;
	}
	E2_ERR_CLEAR

	//the above isn't possible if any directory is involved, and with some
	//filesystems, so put the existing item aside, until it's not needed any more
	gboolean retval = FALSE;
	gchar *aside = e2_utils_get_tempname (VPSTR(dest));
#ifdef E2_VFS
	VPATH adata = { aside, dest->spacedata };
	if (e2_fs_rename (dest, &adata E2_ERR_PTR()))
		_e2_task_backend_rename_error (dest, &adata E2_ERR_PTR());
	else if (e2_fs_rename (replace, dest E2_ERR_PTR()))
	{
		_e2_task_backend_rename_error (replace, dest E2_ERR_PTR());
		e2_fs_rename (&adata, dest E2_ERR_NONE());
	}
	else
	{
		retval = TRUE;
		if (!_e2_task_backend_delete (&adata E2_ERR_PTR()))
			e2_fs_error_local (_("Cannot delete existing %s"), &adata E2_ERR_MSGL());
	}
#else
	if (e2_fs_rename (dest, aside))
		_e2_task_backend_rename_error (dest, aside);
	else if (e2_fs_rename (replace, dest))
	{
		_e2_task_backend_rename_error (replace, dest);
		e2_fs_rename (aside, dest);
	}
	else
	{
		retval = TRUE;
		if (!_e2_task_backend_delete (aside))
			e2_fs_error_local (_("Cannot delete existing %s"), aside);
	}
#endif
	E2_ERR_CLEAR
	g_free (aside);
	return retval;
}
/**
@brief copy the regular file|fifo|socket|device @a src to @a dest
If the item is a regular file, this copies the actual file
- links are traversed to find the file
Prints error message if @a src can't be read, or @a dest can't
be created, then terminates
@param src localised string, absolute path of item to copy
@param dest localised string, absolute path of copy destination
@param copyflags enumerator of copy mode
@param srcstat pointer to stat struct for @a src
@return TRUE if succeeds
*/
static gboolean _e2_task_backend_filecopy (VPATH *src, VPATH *dest,
	E2_FileTaskMode copyflags, const struct stat *srcstat)
{
	//work with a temp name only if the dest exists already
	gchar *temp = e2_task_tempname (VPSTR(dest));
#ifdef E2_VFS
	VPATH tdata = { temp, dest->spacedata };
#endif
//	printd (DEBUG, "dest path is %s", temp);
	if (S_ISREG (srcstat->st_mode))
	{
#ifdef E2_VFS
		if (!e2_fs_copy_file (src, srcstat, &tdata E2_ERR_NONE()))
#else
		if (!e2_fs_copy_file (src, srcstat, temp E2_ERR_NONE()))
#endif
		{
			if (temp != VPSTR(dest))
				g_free (temp);
			return FALSE;
		}
	}
	/*the following mimic the 'cp' app.
	  we do not clear the type-flags when creating these, as that would revert
	  the item to a regular file, but we do re-set the permissions explicitly,
	  to circumvent the mode mask */
	else if (S_ISBLK (srcstat->st_mode)
			|| S_ISCHR (srcstat->st_mode)
			|| S_ISSOCK (srcstat->st_mode))	//CHECKME mknod() doco says nothing about handling sockets this way
	{
		if (mknod (temp, srcstat->st_mode, srcstat->st_rdev))	//CHECKME no need for any vfs treatment
		{
			if (temp != VPSTR(dest))
				g_free (temp);
			E2_ERR_DECLARE
#ifdef E2_VFS
			e2_fs_set_error_from_errno (&E2_ERR_NAME);
#endif
			e2_fs_error_local (_("Cannot create special file %s"), dest E2_ERR_MSGL());
			E2_ERR_CLEAR
			return FALSE;
		}
	}
	else if (S_ISFIFO (srcstat->st_mode))
	{
		if (mkfifo (temp, srcstat->st_mode))	//CHECKME no need for any vfs treatment
		{
			if (temp != VPSTR(dest))
				g_free (temp);
			E2_ERR_DECLARE
#ifdef E2_VFS
			e2_fs_set_error_from_errno (&E2_ERR_NAME);
#endif
			e2_fs_error_local (_("Cannot create FIFO %s"), dest E2_ERR_MSGL());
			E2_ERR_CLEAR
			return FALSE;
		}
	}

#ifdef E2_VFS
	if (temp != VPSTR(dest) && !_e2_task_backend_overwrite (dest, &tdata))
#else
	if (temp != dest && !_e2_task_backend_overwrite ((gchar *)dest, temp))
#endif
	{
#ifdef E2_VFS
		_e2_task_backend_delete (&tdata E2_ERR_NONE());
#else
		_e2_task_backend_delete (temp);
#endif
		g_free (temp);
		return FALSE;
	}
	if (temp != VPSTR(dest))
		g_free (temp);

#ifdef ACL_PERMS
	gboolean (*realfunc) (VPATH *, const struct stat *, VPATH *);
	realfunc = g_atomic_pointer_get (&copyaclfunc);	//atomic alternative to mutex
	if (realfunc != NULL)
		realfunc (src, srcstat, dest);
#endif
	//with an ACL too, as that doesn't include all of the mode, and is not supported
	//by each filesystem
	mode_t mode = srcstat->st_mode & ALLPERMS;
	if (mode & (S_ISUID | S_ISGID))
	{	//a program must not run with the rights of somebody else because it was copied
		struct stat sb;
		if (e2_fs_lstat (dest, &sb E2_ERR_NONE())
			|| sb.st_uid != srcstat->st_uid || sb.st_gid != srcstat->st_gid)
				mode &= ~(S_ISUID | S_ISGID);
	}
	if (!_e2_task_backend_chmod1 (dest, mode E2_ERR_NONE()))
		return FALSE;
	if (copyflags & E2_FTM_SAMETIME) // && !e2_fs_lstat (src, srcstat E2_ERR_NONE()))
	{
		struct utimbuf tb;
		tb.modtime = srcstat->st_mtime;
		tb.actime = srcstat->st_atime;
//		e2_fs_utime (src, &tb E2_ERR_NONE());	//FIXME vfs
		e2_fs_utime (dest, &tb E2_ERR_NONE());
	}

	return TRUE;
}
/**
@brief get path of @a localpath without any link in the path of its directory
In a relative path, ".." refers to the parent of the real directory, regardless
of any link by which that directory was reached.
@param localpath path of an item, which may be a link, or may not exist, localised string
@return newly-allocated, localised, path string, same as @a localpath if that's not absolute
*/
static gchar *_e2_task_backend_real_place (const gchar *localpath)
{
	gchar real[PATH_MAX];
	if (*localpath != G_DIR_SEPARATOR)
		return g_strdup (localpath);
	gchar *dir = g_path_get_dirname (localpath);
	gchar *name = g_path_get_basename (localpath);
	gchar *place = g_build_filename (
		(realpath (dir, real) != NULL) ? real : dir, name, NULL);
	g_free (dir);
	g_free (name);
	return place;
}
/**
@brief get the relative path from the link @a name to @a target
@param target absolute path of the link's target, localised string
@param name absolute path of the link, localised string
@return newly-allocated, localised, path string
*/
static gchar *_e2_task_backend_relative_target (VPATH *target, VPATH *name)
{
	gchar *result;
	gchar *place = _e2_task_backend_real_place (VPSTR(name));
	if (!strcmp (place, VPSTR(name)))
		result = e2_utils_create_relative_path (target, name);
	else
	{
		gchar *real = _e2_task_backend_real_place (VPSTR(target));
#ifdef E2_VFS
		VPATH tdata = { real, target->spacedata };
		VPATH ndata = { place, name->spacedata };
		result = e2_utils_create_relative_path (&tdata, &ndata);
#else
		result = e2_utils_create_relative_path (real, place);
#endif
		g_free (real);
	}
	g_free (place);
	return result;
}
/**
@brief get the absolute path of the target of a link
@param linkto the target as stored in the link, absolute or relative, localised string
@param src absolute path of the link, localised string
@param depth the count of directories from the root of a tree which is copied to
 the directory of the link, or -1 if the link is not copied as part of a tree
@return newly-allocated, localised, path string, or NULL if a relative target
 doesn't leave the tree, so it's just as good for the copy of the link
*/
static gchar *_e2_task_backend_absolute_target (const gchar *linkto,
	const gchar *src, gint depth)
{
	if (*linkto == G_DIR_SEPARATOR)
		return g_strdup (linkto);

	if (depth >= 0)
	{
		gchar **names = g_strsplit (linkto, G_DIR_SEPARATOR_S, -1), **walker;
		for (walker = names; *walker != NULL && depth >= 0; walker++)
		{
			if (!strcmp (*walker, ".."))
				depth--;
			else if (**walker != '\0' && strcmp (*walker, "."))
				depth++;
		}
		g_strfreev (names);
		if (depth >= 0)
			return NULL;
	}

	gchar *place = _e2_task_backend_real_place (src);
	gchar *dir = g_path_get_dirname (place);
	g_free (place);
	//apply the leading ".." while it's certain that no link is affected
	while (*linkto == '.' || *linkto == G_DIR_SEPARATOR)
	{
		gint count = strspn (linkto, ".");
		if (count > 2 || (linkto[count] != G_DIR_SEPARATOR && linkto[count] != '\0'))
			break;	//just a name which starts like that
		if (count == 2)
		{
			gchar *parent = g_path_get_dirname (dir);
			g_free (dir);
			dir = parent;
		}
		linkto += count;
		linkto += strspn (linkto, G_DIR_SEPARATOR_S);
	}
	gchar *target = (*linkto == '\0') ? g_strdup (dir) :
		g_build_filename (dir, linkto, NULL);
	g_free (dir);
	return target;
}
/**
@brief 'copy' soft link itself (ie no traverse to link target)
This creates a new symlink to the original target (which may be relative).
It may be used during a direct or recursive copy. If relative links are wanted,
the new link has a path which leads to the same item as the original one does,
except that a relative target in a tree which is copied means the copy of that
target.
Possible errors:
 *EEXIST
 There is already an existing item named newname
 (meaning, here, some unknown process created that item since we
deleted one of that same name !)
 *EROFS
 The new link item can't be created on a read-only file system.
 *ENOSPC
  The directory or file system cannot be extended to make the new link.
 *EIO
  A hardware error occurred while reading or writing data on the disk.

Any error messages expect BGL to be open
@param src localised string, absolute path of link to copy (a link "name")
@param dest localised string, absolute path of new link name (also a link "name")
@param depth the count of directories from the root of a tree which is copied to
 the directory of @a src, or -1 if only the link is copied
@param copyflags enumerator of copy mode (E2_FTM_SAMETIME may be used)
# * @param srcstat pointer to stat struct for @a src, UNUSED unless E2_FTM_SAMETIME is in effect
@return TRUE if succeeds
*/
static gboolean _e2_task_backend_linkcopy1 (VPATH *src, VPATH *dest, gint depth)
{
	gchar linkto[PATH_MAX];	//+NAME_MAX];
#ifdef E2_VFS
	VPATH sdata;
	VPATH tdata;
#endif
	E2_ERR_DECLARE

	//get target of link to copy
	gint len = e2_fs_readlink (src, linkto, sizeof (linkto) E2_ERR_PTR());
	if (len > 0)
	{
		if (e2_option_bool_get ("relative-symlinks"))
		{
			gchar *target = _e2_task_backend_absolute_target (linkto,
				VPSTR(src), depth);
			if (target != NULL)
			{
#ifdef E2_VFS
				sdata.path = target; sdata.spacedata = src->spacedata;
				gchar *relative = _e2_task_backend_relative_target (&sdata, dest);
#else
				gchar *relative = _e2_task_backend_relative_target (target, dest);
#endif
				g_strlcpy (linkto, relative, sizeof (linkto));
				g_free (relative);
				g_free (target);
			}
		}

		gchar *temp = e2_task_tempname (VPSTR(dest));
#ifdef E2_VFS
		sdata.path = linkto; sdata.spacedata = src->spacedata;
		tdata.path = temp; tdata.spacedata = dest->spacedata;
		if (!e2_fs_symlink (&sdata, &tdata E2_ERR_NONE()))
#else
		if (!e2_fs_symlink (linkto, temp E2_ERR_NONE()))
#endif
		{
			gboolean retval = TRUE;
			if (temp != VPSTR(dest))
			{
#ifdef E2_VFS
				retval = _e2_task_backend_overwrite (dest, &tdata);
				if (!retval)
					_e2_task_backend_delete (&tdata E2_ERR_NONE());
#else
				retval = _e2_task_backend_overwrite (dest, temp);
				if (!retval)
					_e2_task_backend_delete (temp);
#endif
				g_free (temp);
			}
/*FIXME this does nothing to a symlink, it changes the link target
there is no lutime ..
			if (retval && (copyflags & E2_FTM_SAMETIME))
			{
				struct utimbuf tb;
				tb.modtime = srcstat->st_mtime;
				tb.actime = srcstat->st_atime;
				e2_fs_utime (dest, &tb E2_ERR_NONE());
			}
*/
			return retval;
		}
		if (temp != VPSTR(dest))
			g_free (temp);
		e2_fs_error_local (_("Cannot create new link to %s"),
#ifdef E2_VFS
			&sdata E2_ERR_MSGL());
#else
			linkto E2_ERR_MSGL());
#endif
		E2_ERR_CLEAR
		return FALSE;
	}
	else
	{
		e2_fs_error_local (_("Cannot get target info for link %s"), src E2_ERR_MSGL());
		E2_ERR_CLEAR
		return FALSE;
	}
}
/**
@brief make a directory @a dest during a recursive dir copy task
This creates the dir always with permissions for its owner only. The 'real' mode
is to be set later, when the content is complete. So others can't read what's in
a private directory, until then.
An error message is printed if the task fails for any reason.
Possible errors:
Name errors - see _e2_task_nftwfunc_delete documentation
 *EACCES
No write permission for the parent directory to which the new
directory is to be added.
 *EEXIST
A file named filename already exists (but in this context, it
should have been deleted already)
  *EMLINK
The parent directory has too many links (entries).
 *ENOSPC
The file system doesn't have enough room to create the
new directory.
 *EROFS
The parent directory of the directory being created is on
a read-only file system

@param dest localised string, absolute path of dir to create

@return TRUE if succeeds
*/
static gboolean _e2_task_backend_mkdir1 (VPATH *dest)
{
	E2_ERR_DECLARE
	if (e2_fs_mkdir (dest, S_IRWXU E2_ERR_PTR()))
	{
		e2_fs_error_local (_("Cannot create directory %s"), dest E2_ERR_MSGL());
		E2_ERR_CLEAR
		return FALSE;
	}
	return TRUE;
}
/**
@brief check whether @a localpath is a directory, not a link to one
@param localpath virtual path with localised absolute path of item to check
@return TRUE if @a localpath is a real directory
*/
static gboolean _e2_task_backend_is_realdir (VPATH *localpath)
{
	struct stat sb;
	return (!e2_fs_lstat (localpath, &sb E2_ERR_NONE()) && S_ISDIR (sb.st_mode));
}
/**
@brief check whether is ok to overwrite @a dest
@param src virtual path with localised absolute path of item to copy/move
@param dest virtual path with localised absolute path existing item to be overwritten
@param mode pointer to store for flag to update
@param retval pointer to store for treewalk exit code to update
@return code corresponding to user's choice
*/
static DialogButtons _e2_task_backend_confirm (VPATH *src, VPATH *dest,
	E2_FileTaskMode *mode, E2_TwResult *retval)
{
	//note: no change to task status while waiting
	DialogButtons choice = e2_dialog_ow_check (src, dest, BOTHALL);
	switch (choice)
	{
		case YES_TO_ALL:
			*mode &= ~E2_FTM_CHECK;
		case OK:
		case CANCEL:
			*retval = E2TW_CONTINUE;
			break;
		default:
			*retval = E2TW_STOP;
			break;
	}
	return choice;
}
/**
@brief callback function for recursive directory copying
This is called for each item in the directory to be copied.
Treewalk is breadth-first, not physical
@param localpath absolute path of item to copy, localised string
@param statptr pointer to struct stat with info about @a localpath
@param status code from the walker, indicating what type of report it is
@param user_data pointer to user-specified data

@return completion code: E2TW_CONTINUE if succeeds, others as appropriate
*/
static E2_TwResult _e2_task_twcb_copy (VPATH *localpath,
	const struct stat *statptr, E2_TwStatus status, E2_CopyData *user_data)
{
	if (e2_task_progress_stopped ())
		return E2TW_STOP;	//abandoned by the user
	E2_TwResult retval = E2TW_CONTINUE;
	mode_t mode = statptr->st_mode;
	E2_ERR_DECLARE
	gchar *dest = e2_utils_strcat (user_data->newroot,
		VPSTR(localpath) + user_data->oldroot_len);
#ifdef E2_VFS
	VPATH ddata = { dest, user_data->destspace };
#endif

	switch (status)
	{
		DialogButtons choice;
		E2_DirEnt *dirfix;
		GList *member;

		case E2TW_DP:	//dir completed
			//revert and set dir permissions, times if needed
			for (member = g_list_last (user_data->dirdata); member != NULL; member = member->prev)
			{
				dirfix = member->data;
				if (dirfix != NULL)
				{
					if (!strcmp (dirfix->path, localpath))
					{
#ifdef ACL_PERMS
						gboolean (*realfunc) (VPATH *, const struct stat *, VPATH  *);
						realfunc = g_atomic_pointer_get (&copyaclfunc);//atomic alternative to mutex
						if (realfunc != NULL)
# ifdef E2_VFS
							realfunc (localpath, statptr, &ddata);
# else
							realfunc (localpath, statptr, dest);
# endif
#endif
						if ((statptr->st_mode & ALLPERMS) != dirfix->mode
							&& !_e2_task_backend_chmod1 (localpath,
								dirfix->mode E2_ERR_PTR()))
							retval = E2TW_FIXME;	//CHECKME - want cleanup of copied file to continue
						if (user_data->taskmode & E2_FTM_SAMETIME)
						{
							struct utimbuf tb;
							tb.modtime = statptr->st_mtime;	//dirfix->modtime;
							tb.actime = statptr->st_atime;	//dirfix->axstime;
	//						if (e2_fs_utime ((gchar *)filename, &tb E2_ERR_NONE()))
	//							retval = E2TW_FIXME;
#ifdef E2_VFS
							if (e2_fs_utime (&ddata, &tb E2_ERR_NONE()))	//FIXME use E2_ERR_PTR if no error yet
#else
							if (e2_fs_utime (dest, &tb E2_ERR_NONE()))	//FIXME use E2_ERR_PTR if no error yet
#endif
								retval = E2TW_FIXME;
						}
#ifdef E2_VFS
						if (!_e2_task_backend_chmod1 (&ddata, dirfix->mode E2_ERR_PTR()))
#else
						if (!_e2_task_backend_chmod1 (dest, dirfix->mode E2_ERR_PTR()))
#endif
							retval = E2TW_FIXME;
						g_free (dirfix->path);
						DEALLOCATE (E2_DirEnt, dirfix);
						user_data->dirdata = g_list_delete_link (user_data->dirdata, member);
						break;
					}
				}
//				else //should never happen CHECKME ok to delete while interating ?
//					user_data->dirdata = g_list_delete_link (user_data->dirdata, member);
			}
			break;
		case E2TW_DRR:	//dir now readable
		case E2TW_D:  //dir
			if ((user_data->taskmode & E2_FTM_MERGE) //doing a merge-copy
#ifdef E2_VFS
				&& e2_fs_access2 (&ddata E2_ERR_PTR()) == 0)	//destination item exists already
#else
				&& e2_fs_access2 (dest E2_ERR_PTR()) == 0)	//destination item exists already
#endif
			{
				if (user_data->taskmode & E2_FTM_KEEP)
				{	//enter only a real dir, keep any other existing item
#ifdef E2_VFS
					if (!_e2_task_backend_is_realdir (&ddata))
#else
					if (!_e2_task_backend_is_realdir (dest))
#endif
						retval |= E2TW_SKIPSUB;
					break;
				}
#ifdef E2_VFS
				if (e2_fs_is_dir3 (&ddata E2_ERR_PTR())) //destination is a dir also
#else
				if (e2_fs_is_dir3 (dest E2_ERR_PTR())) //destination is a dir also
#endif
					//CHECKME equal-base-name check ? (for copy-as task)
					break;
				if (user_data->taskmode & E2_FTM_CHECK)
				{
					choice = _e2_task_backend_confirm (localpath,
#ifdef E2_VFS
						&ddata,
#else
						dest,
#endif
						&user_data->taskmode, &retval);
					if (choice == CANCEL || choice == NO_TO_ALL)
					{
						retval |= E2TW_SKIPSUB;
						break;
					}
				}
			}

			if (e2_fs_tw_adjust_dirmode (localpath, statptr, X_OK) != 0
#ifdef E2_VFS
				&& _e2_task_backend_mkdir1 (&ddata))
#else
				&& _e2_task_backend_mkdir1 (dest))
#endif
			{
				//store data about the dir, for later cleanup
				dirfix = ALLOCATE (E2_DirEnt);
				CHECKALLOCATEDWARNT (dirfix, retval = E2TW_STOP; break;)
				dirfix->path = g_strdup (VPSTR(localpath));
				dirfix->mode = mode & ALLPERMS;
				if (user_data->taskmode & E2_FTM_SAMETIME)
				{ //arrange to set times later, if the DP report doesn't happen
					dirfix->modtime = statptr->st_mtime;
					dirfix->axstime = statptr->st_atime;
				}
				user_data->dirdata = g_list_append (user_data->dirdata, dirfix);
			}
			else
				retval |= E2TW_SKIPSUB;
			break;
		case E2TW_DM:	//dir, not opened due to different file system
		case E2TW_DL:	//dir, not opened due to tree-depth limit (reported upstream)
		case E2TW_DNR:	//unreadable dir (for which, error is reported upstream)
			if ((user_data->taskmode & E2_FTM_MERGE) //doing a merge-copy
#ifdef E2_VFS
				&& e2_fs_access2 (&ddata E2_ERR_PTR()) == 0)	//destination item exists already
#else
				&& e2_fs_access2 (dest E2_ERR_PTR()) == 0)	//destination item exists already
#endif
			{
				if (user_data->taskmode & E2_FTM_KEEP)
				{	//keep the existing item, an existing dir misses the contents
#ifdef E2_VFS
					if (_e2_task_backend_is_realdir (&ddata))
#else
					if (_e2_task_backend_is_realdir (dest))
#endif
						retval = E2TW_FIXME;
					break;
				}
#ifdef E2_VFS
				if (e2_fs_is_dir3 (&ddata E2_ERR_PTR())) //destination is a dir also
#else
				if (e2_fs_is_dir3 (dest E2_ERR_PTR())) //destination is a dir also
#endif
					//CHECKME equal-base-name check ? (for copy-as task)
				{
					retval = E2TW_FIXME;
					break;
				}
				if (user_data->taskmode & E2_FTM_CHECK)
				{
					choice = _e2_task_backend_confirm (localpath,
#ifdef E2_VFS
						&ddata,
#else
						dest,
#endif
						&user_data->taskmode, &retval);
					if (choice == CANCEL || choice == NO_TO_ALL)
					{
						retval = E2TW_FIXME;
						break;
					}
				}
			}

#ifdef E2_VFS
			if (_e2_task_backend_mkdir1 (&ddata))
#else
			if (_e2_task_backend_mkdir1 (dest))
#endif
			{
				if (user_data->taskmode & E2_FTM_SAMETIME)
				{
					struct utimbuf tb;
					tb.modtime = statptr->st_mtime;
					tb.actime = statptr->st_atime;
#ifdef E2_VFS
					e2_fs_utime (&ddata, &tb E2_ERR_NONE());	//FIXME use E2_ERR_PTR if no error yet
#else
					e2_fs_utime (dest, &tb E2_ERR_NONE());	//FIXME use E2_ERR_PTR if no error yet
#endif
				}
#ifdef E2_VFS
				_e2_task_backend_chmod1 (&ddata, mode & ALLPERMS E2_ERR_PTR());
#else
				_e2_task_backend_chmod1 (dest, mode & ALLPERMS E2_ERR_PTR());
#endif
			}
			retval = E2TW_FIXME;
			break;
		case E2TW_F:  //file
		case E2TW_SL:  //link
		case E2TW_SLN:  //bad link
			if ((user_data->taskmode & (E2_FTM_MERGE | E2_FTM_KEEP))
					== (E2_FTM_MERGE | E2_FTM_KEEP)	//keep existing items
#ifdef E2_VFS
				&& e2_fs_access2 (&ddata E2_ERR_NONE()) == 0)
#else
				&& e2_fs_access2 (dest E2_ERR_NONE()) == 0)
#endif
				break;
			if ((user_data->taskmode & E2_FTM_MERGE) //doing a merge-copy
				&& (user_data->taskmode & E2_FTM_CHECK)	//confirm overwrite
#ifdef E2_VFS
				&& e2_fs_access2 (&ddata E2_ERR_NONE()) == 0)	//destination item exists already
#else
				&& e2_fs_access2 (dest E2_ERR_NONE()) == 0)	//destination item exists already
#endif
			{
				choice = _e2_task_backend_confirm (localpath,
#ifdef E2_VFS
					&ddata,
#else
					dest,
#endif
					&user_data->taskmode, &retval);
				if (choice == CANCEL || choice == NO_TO_ALL)
					break;
			}
			if (status == E2TW_F)
			{
#ifdef E2_VFS
				if (!_e2_task_backend_filecopy (localpath, &ddata,
#else
				if (!_e2_task_backend_filecopy (localpath, dest,
#endif
						user_data->taskmode, statptr))
							retval = E2TW_FIXME;	//E2TW_STOP;
			}
			else	//a link
			{
				gint depth = -1;	//the path from the root starts with a separator
				const gchar *s;
				for (s = VPSTR(localpath) + user_data->oldroot_len; *s != '\0'; s++)
				{
					if (*s == G_DIR_SEPARATOR)
						depth++;
				}
#ifdef E2_VFS
				if (!_e2_task_backend_linkcopy1 (localpath, &ddata, depth))
#else
				if (!_e2_task_backend_linkcopy1 ((gchar *)localpath, dest, depth))
#endif
					retval =  E2TW_FIXME;	//FTW_STOP;
/* changing link times ALWAYS fails
				if (retval == E2TW_CONTINUE && user_data->taskmode & E2_FTM_SAMETIME)
				{
					struct utimbuf tb;
					tb.modtime = statptr->st_mtime;	//dirfix->modtime;
					tb.actime = statptr->st_atime;	//dirfix->axstime;
					if (e2_fs_utime (dest, &tb E2_ERR_NONE()))
						retval = E2TW_FIXME;
				}
*/
			}
			break;
//		case E2TW_NS:	//un-statable item (error message upstream
		default:
			retval = E2TW_FIXME;	//E2TW_STOP;
			break;
	}

	g_free (dest);

#ifdef DEBUG_MESSAGES
	if (retval != E2TW_CONTINUE)
		printd (DEBUG, "Error code for %s is %d", localpath,
# ifdef E2_VFS
		E2_ERR_NAME->code
# else
		errno
# endif
	);
#endif

#ifdef E2_VFS
	if (user_data->operr != NULL && *(user_data->operr) == NULL)
		*(user_data->operr) = E2_ERR_NAME;
	else
		E2_ERR_CLEAR
#endif

	if (retval & E2TW_SKIPSUB)
		user_data->continued_after_problem = TRUE;
	if (retval & E2TW_FIXME)
	{
		user_data->continued_after_problem = TRUE;
		retval &= ~E2TW_FIXME;	//continue after bad item
	}

	return retval;  //CHECKME report (some/all?) errors, else it keeps trying & hangs
}

  /******************/
 /***** public *****/
/******************/

/**
@brief copy item @a src to @a dest
Directories, links, others are handled distinctly
Assumes BGL is open
@param src localised string, absolute path of item to copy
@param dest localised string, absolute path of copy destination
@param mode flags determining specific features for the copying
@return TRUE if copy succeeds entirely
*/
gboolean e2_task_backend_copy (VPATH *src, VPATH *dest, E2_FileTaskMode mode)
{
	//decide whether src is a dir, link or other
	struct stat statbuf;
	E2_ERR_DECLARE

	if (e2_fs_lstat (src, &statbuf E2_ERR_PTR()))
	{
		e2_fs_error_local (_("Cannot get information about %s"), src E2_ERR_MSGL());
		E2_ERR_CLEAR
		return FALSE;
	}

	if (S_ISDIR (statbuf.st_mode))
	{	//recursive copy dir contents
		//park parameters where they can be accessed by helpers
		E2_CopyData data;
#ifdef E2_VFS
		data.operr = &E2_ERR_NAME;
		data.destspace = dest->spacedata;
#endif
		data.taskmode = mode;
		data.continued_after_problem = FALSE;
		data.oldroot_len = strlen (VPSTR(src));
		if (mode & E2_FTM_MERGE)
			data.newroot = VPSTR(dest);
		else
			//work with a temp name (top-level dir) only if the dest exists already
			data.newroot = e2_task_tempname (VPSTR(dest));
		data.dirdata = NULL;

		gboolean retval = e2_fs_tw (src, _e2_task_twcb_copy, &data, -1,
		//flags for: cb-errors, no thru-links, breadth-first
#ifdef E2_VFS
			E2TW_XERR |
#endif
			E2TW_PHYS E2_ERR_PTR());

		//cleanups mostly done in twcb, but there may have been a DNR fix,
		//or an error which aborted the walk
		if (data.dirdata != NULL)
		{	//revert old and new dir permissions etc, LIFO order
#ifdef E2_VFS
			VPATH fixdata;
			fixdata.spacedata = dest->spacedata;
#endif
			GList *member;
			for (member = g_list_last (data.dirdata); member != NULL; member = member->prev)
			{
				E2_DirEnt *dirfix = member->data;

				gchar *dstr = e2_utils_strcat (data.newroot,
					dirfix->path + data.oldroot_len);
#ifdef E2_VFS
				fixdata.path = dstr;
#endif
				if (mode & E2_FTM_SAMETIME)
				{
					struct utimbuf tb;
					tb.modtime = dirfix->modtime;
					tb.actime = dirfix->axstime;
/*					if (e2_fs_utime (dirfix->path, &tb E2_ERR_PTR()))
					{
						//FIXME vfs handle error
						E2_ERR_CLEAR
						data.continued_after_problem = TRUE;	//FIXME a more useful message from this
					}
*/
#ifdef E2_VFS
					if (e2_fs_utime (&fixdata, &tb E2_ERR_PTR()))
#else
					if (e2_fs_utime (dstr, &tb E2_ERR_PTR()))
#endif
					{
						//FIXME vfs handle error
						E2_ERR_CLEAR
						data.continued_after_problem = TRUE;	//FIXME a more useful message from this
					}
				}

#ifdef E2_VFS
				if (!_e2_task_backend_chmod1 (&fixdata, dirfix->mode E2_ERR_PTR()))
#else
				if (!_e2_task_backend_chmod1 (dstr, dirfix->mode E2_ERR_PTR()))
#endif
				{
					E2_ERR_CLEAR
					data.continued_after_problem = TRUE;	//FIXME a more useful message from this
				}
				//the source needs a change only if that was made accessible
				struct stat sb;
#ifdef E2_VFS
				fixdata.path = dirfix->path;
				if (!e2_fs_lstat (&fixdata, &sb E2_ERR_NONE())
					&& (sb.st_mode & ALLPERMS) != dirfix->mode
					&& !_e2_task_backend_chmod1 (&fixdata, dirfix->mode E2_ERR_PTR()))
#else
				if (!e2_fs_lstat (dirfix->path, &sb)
					&& (sb.st_mode & ALLPERMS) != dirfix->mode
					&& !_e2_task_backend_chmod1 (dirfix->path, dirfix->mode))
#endif
				{
					E2_ERR_CLEAR
					data.continued_after_problem = TRUE;	//FIXME a more useful message from this
				}

				g_free (dstr);
				g_free (dirfix->path);
				DEALLOCATE (E2_DirEnt, dirfix);
			}
			g_list_free (data.dirdata);
		}

		if (!retval && e2_task_progress_stopped ())
		{	//abandoned by the user: no part-copy, but a merge keeps what it added
			if (!(mode & E2_FTM_MERGE))
			{
#ifdef E2_VFS
				VPATH tdata = { data.newroot, dest->spacedata };
				_e2_task_backend_delete (&tdata E2_ERR_NONE());
#else
				_e2_task_backend_delete (data.newroot E2_ERR_NONE());
#endif
			}
			E2_ERR_CLEAR
			if (data.newroot != VPSTR(dest))
				g_free (data.newroot);
			return FALSE;
		}
		if (data.continued_after_problem)
		{
			e2_fs_error_simple (_("Cannot copy all of %s"), src);
		}
		//after reverting modes (cuz the temp names are stored in the list
		if (retval)
		{
#ifdef E2_VFS
			VPATH tdata = { data.newroot, dest->spacedata };
#endif
			if (data.continued_after_problem)
			{
				//a merge destination is the user's existing dir, leave its name
				if (!(mode & E2_FTM_MERGE) &&
#ifdef E2_VFS
					!e2_fs_access2 (&tdata E2_ERR_NONE()))
#else
					!e2_fs_access2 (data.newroot E2_ERR_NONE()))
#endif
				{
					gchar *temp2, *temp3;
					temp2 = g_strconcat (VPSTR(dest), "-",_("incomplete"), NULL);
					temp3 = e2_task_tempname (temp2);
					//Best-effort naming of partial output; the copy still fails
					//regardless of whether this rename succeeds.
#ifdef E2_VFS
					VPATH t3data = { temp3, dest->spacedata };
					(void) e2_task_backend_rename (&tdata, &t3data);
#else
					(void) e2_task_backend_rename (data.newroot, temp3);
#endif
					if (temp3 != temp2)
						g_free (temp3);
					g_free (temp2);
				}
				retval = FALSE; //cuz we 'continued after problem'
			}
			else //!data.continued...
				if (data.newroot != VPSTR(dest))
			{
/*				if (mode & E2_FTM_BACKUP)
				{
					get backup name
					retval = e2_task_backend_move (dest, backup)
					rename
				}
				else if (mode & E2_FTM_TRASH)
				{
					pack art, get from
					retval = e2_task_trashit (gpointer from, E2_ActionRuntime *art)
					free art
					rename
				}
				else
*/
				if (!(mode & E2_FTM_MERGE))
				{
#ifdef E2_VFS
					retval = _e2_task_backend_overwrite (dest, &tdata);
					if (!retval)
						_e2_task_backend_delete (&tdata E2_ERR_NONE());
#else
					retval = _e2_task_backend_overwrite (dest, data.newroot);
					if (!retval)
						_e2_task_backend_delete (data.newroot);
#endif
				}
			}
		}
		else //!retval
		{
			E2_ERR_CLEAR
		}
		if (data.newroot != VPSTR(dest))
			g_free (data.newroot);
		return retval;
	}
	else //not a dir
		if (S_ISLNK (statbuf.st_mode))
			//handle links separately, to avoid 'look-through'
			return (_e2_task_backend_linkcopy1 (src, dest, -1));
	else	//not dir or link
		return (_e2_task_backend_filecopy (src, dest, mode, &statbuf));
}
/**
@brief move file @a src to @a dest
@param src localised string, absolute path of item to move
@param dest localised string, absolute path of move destination
@return TRUE if move succeeds
*/
gboolean e2_task_backend_move (VPATH *src, VPATH *dest)
{
	if (e2_fs_mount_is_mountpoint (src))
		return FALSE;
	//work with a temp name only if the dest exists already
	gchar *temp = e2_task_tempname (VPSTR(dest));
#ifdef E2_VFS
	VPATH tdata = { temp, dest->spacedata };
#endif

	E2_ERR_DECLARE
#ifdef E2_VFS
	if (e2_fs_rename (src, &tdata E2_ERR_PTR()))
#else
	if (e2_fs_rename (src, temp E2_ERR_PTR()))
#endif
	{
		if (temp != VPSTR(dest))
			g_free (temp);
		if (E2_ERR_IS (EXDEV))
		{	//have to copy to another device
			E2_ERR_CLEAR
			//if the copy is abandoned by the user, src remains intact
			return ( e2_task_backend_copy (src, dest, E2_FTM_SAMETIME)
				&& e2_task_backend_delete (src) );
		}
		else
		{
			gchar *utf = F_DISPLAYNAME_FROM_LOCALE (VPSTR(src));
			gchar *utf2 = F_DISPLAYNAME_FROM_LOCALE (VPSTR(dest));
			gchar *msg = g_strdup_printf (_("Cannot move %s to %s"), utf, utf2);
			e2_fs_error (msg E2_ERR_MSGL());
			E2_ERR_CLEAR
			F_FREE (utf, VPSTR(src));
			F_FREE (utf2, VPSTR(dest));
			g_free (msg);
			return FALSE;
		}
	}
#ifdef E2_VFS
	else if (temp != VPSTR(dest) && !_e2_task_backend_overwrite (dest, &tdata))
#else
	else if (temp != dest && !_e2_task_backend_overwrite (dest, temp))
#endif
	{	//back to where it was
#ifdef E2_VFS
		e2_fs_rename (&tdata, src E2_ERR_NONE());
#else
		e2_fs_rename (temp, src);
#endif
		g_free (temp);
		return FALSE;
	}
	if (temp != VPSTR(dest))
		g_free (temp);
	return TRUE;
}
/**
@brief move the contents of dir @a src into the existing dir @a dest
Each item missing from @a dest is moved there. Where both dirs have a dir (not
a link to one) with the same name, that is merged in the same way. Any other
item which exists in @a dest is kept there, and the source item stays in @a src.
@a src is removed if it ends up empty.
@param src localised string, absolute path of dir whose contents are to be moved
@param dest localised string, absolute path of existing dir to receive them
@return TRUE unless some item could not be moved (kept items are not failures)
*/
gboolean e2_task_backend_move_merge (VPATH *src, VPATH *dest)
{
	if (e2_fs_mount_is_mountpoint (src))
		return FALSE;

	GList *member, *entries = (GList *)e2_fs_dir_foreach (src, E2_DIRWATCH_NO,
		NULL, NULL, NULL E2_ERR_NONE());
	if (E2DREAD_FAILED (entries))
		return (e2_fs_error_simple (_("Cannot open directory %s"), src));

	gboolean retval = TRUE;
	GString *s = g_string_sized_new (PATH_MAX);
	GString *d = g_string_sized_new (PATH_MAX);
#ifdef E2_VFS
	VPATH sdata = { NULL, src->spacedata };
	VPATH ddata = { NULL, dest->spacedata };
#endif
	for (member = entries; member != NULL; member = member->next)
	{
		const gchar *name = (const gchar *)member->data;
		if (!strcmp (name, ".."))
			continue;
		if (e2_task_progress_stopped ())
			break;	//abandoned by the user, the rest stays in src
		g_string_printf (s, "%s"G_DIR_SEPARATOR_S"%s", VPSTR(src), name);
		g_string_printf (d, "%s"G_DIR_SEPARATOR_S"%s", VPSTR(dest), name);
#ifdef E2_VFS
		sdata.path = s->str;
		ddata.path = d->str;
		if (e2_fs_access2 (&ddata E2_ERR_NONE()) != 0)	//missing from dest
			retval = e2_task_backend_move (&sdata, &ddata) && retval;
		else if (_e2_task_backend_is_realdir (&sdata)
			&& _e2_task_backend_is_realdir (&ddata))
			retval = e2_task_backend_move_merge (&sdata, &ddata) && retval;
#else
		if (e2_fs_access2 (d->str E2_ERR_NONE()) != 0)	//missing from dest
			retval = e2_task_backend_move (s->str, d->str) && retval;
		else if (_e2_task_backend_is_realdir (s->str)
			&& _e2_task_backend_is_realdir (d->str))
			retval = e2_task_backend_move_merge (s->str, d->str) && retval;
#endif
		//otherwise keep the existing item
	}
	e2_list_free_with_data (&entries);
	g_string_free (s, TRUE);
	g_string_free (d, TRUE);

	//fails if anything was kept or not moved, the dir is then retained
	e2_fs_rmdir (src E2_ERR_NONE());
	return retval;
}
/**
@brief check whether @a target and @a name are the same item
That may be so for different paths, if there's a link in any of them
@param target absolute path of an item, localised string
@param name absolute path of another item, localised string

@return TRUE if they are the same, but not if they are different (hard-linked) names for the same data
*/
static gboolean _e2_task_backend_same_item (VPATH *target, VPATH *name)
{
	struct stat sb, sb2;
	if (e2_fs_lstat (target, &sb E2_ERR_NONE())
		|| e2_fs_lstat (name, &sb2 E2_ERR_NONE())
		|| sb.st_ino != sb2.st_ino || sb.st_dev != sb2.st_dev)
			return FALSE;
	if (S_ISDIR (sb.st_mode) || sb.st_nlink == 1)
		return TRUE;

	gchar *base1 = g_path_get_basename (VPCSTR (target));
	gchar *base2 = g_path_get_basename (VPCSTR (name));
	gchar *dir1 = g_path_get_dirname (VPCSTR (target));
	gchar *dir2 = g_path_get_dirname (VPCSTR (name));
#ifdef E2_VFS
	VPATH data1 = { dir1, target->spacedata };
	VPATH data2 = { dir2, name->spacedata };
	gboolean same = !strcmp (base1, base2)
		&& !e2_fs_stat (&data1, &sb E2_ERR_NONE()) && !e2_fs_stat (&data2, &sb2 E2_ERR_NONE())
#else
	gboolean same = !strcmp (base1, base2)
		&& !e2_fs_stat (dir1, &sb) && !e2_fs_stat (dir2, &sb2)
#endif
		&& sb.st_ino == sb2.st_ino && sb.st_dev == sb2.st_dev;
	g_free (base1);
	g_free (base2);
	g_free (dir1);
	g_free (dir2);
	return same;
}
/**
@brief create soft link named @a name to @a target
@param target localised string, absolute path of item to link to
@param name localised string, absolute or relative path of link
@return TRUE if creation succeeds
*/
gboolean e2_task_backend_link (VPATH *target, VPATH *name)
{
	if (_e2_task_backend_same_item (target, name))
	{	//the item would be replaced by a link to itself
		errno = EEXIST;
		E2_ERR_DECLARE
#ifdef E2_VFS
		e2_fs_set_error_from_errno (&E2_ERR_NAME);
#endif
		e2_fs_error_local (_("Cannot create link to %s"), target E2_ERR_MSGL());
		E2_ERR_CLEAR
		return FALSE;
	}
	gchar *freeme;
	//work with a temp name only if the dest exists already
	gchar *temp = e2_task_tempname (VPSTR(name));
#ifdef E2_VFS
	VPATH tdata = { temp, name->spacedata };
	VPATH fdata;
#endif
	if (e2_option_bool_get ("relative-symlinks"))
	{
		freeme = _e2_task_backend_relative_target (target, name);
#ifdef E2_VFS
		fdata.path = freeme;
		fdata.spacedata = name->spacedata;
#endif
	}
	else
		freeme = NULL;

	E2_ERR_DECLARE
#ifdef E2_VFS
	if (e2_fs_symlink ((freeme == NULL) ? target : &fdata, &tdata E2_ERR_PTR()))
#else
	if (e2_fs_symlink ((freeme == NULL) ? target : freeme, temp E2_ERR_PTR()))
#endif
	{
		e2_fs_error_local (_("Cannot create link to %s"), target E2_ERR_MSGL());
		if (temp != VPSTR(name))
			g_free (temp);
		if (freeme != NULL)
			g_free (freeme);
		E2_ERR_CLEAR
		return FALSE;
	}
#ifdef E2_VFS
	else if (temp != VPSTR(name) && !_e2_task_backend_overwrite (name, &tdata))
#else
	else if (temp != name && !_e2_task_backend_overwrite (name, temp))
#endif
	{
#ifdef E2_VFS
		e2_fs_unlink (&tdata E2_ERR_NONE());
#else
		e2_fs_unlink (temp);
#endif
		g_free (temp);
		if (freeme != NULL)
			g_free (freeme);
		return FALSE;
	}
	if (temp != VPSTR(name))
		g_free (temp);
	if (freeme != NULL)
		g_free (freeme);
	return TRUE;
}
/**
@brief rename item named @a oldsrc to @a newsrc
Assumes BGL is off/open, for any error message
@param oldsrc localised string, absolute path of item to rename
@param newsrc localised string, absolute path of new name
@return TRUE if rename succeeds
*/
gboolean e2_task_backend_rename (VPATH *oldsrc, VPATH *newsrc)
{
	if (e2_fs_mount_is_mountpoint (oldsrc))
		return FALSE;
	E2_ERR_DECLARE
	//work with a temp name only if the dest exists already
	gchar *temp = e2_task_tempname (VPSTR(newsrc));
#ifdef E2_VFS
	VPATH tdata = { temp, newsrc->spacedata };
	if (e2_fs_rename (oldsrc, &tdata E2_ERR_PTR()))
#else
	if (e2_fs_rename (oldsrc, temp E2_ERR_PTR()))
#endif
	{
		_e2_task_backend_rename_error (oldsrc, newsrc E2_ERR_PTR());
		E2_ERR_CLEAR
		if (temp != VPSTR(newsrc))
			g_free (temp);
		return FALSE;
	}
#ifdef E2_VFS
	else if (temp != VPSTR(newsrc) && !_e2_task_backend_overwrite (newsrc, &tdata))
#else
	else if (temp != newsrc && !_e2_task_backend_overwrite (newsrc, temp))
#endif
	{	//back to the former name
#ifdef E2_VFS
		e2_fs_rename (&tdata, oldsrc E2_ERR_NONE());
#else
		e2_fs_rename (temp, oldsrc);
#endif
		g_free (temp);
		return FALSE;
	}
	if (temp != VPSTR(newsrc))
		g_free (temp);
	return TRUE;
}
/**
@brief delete item @a localpath
@param localpath data ibncluding localised string, absolute path of item to delete
@return TRUE if delete succeeds
*/
gboolean e2_task_backend_delete (VPATH *localpath)
{
	E2_ERR_DECLARE
	if (_e2_task_backend_delete (localpath E2_ERR_PTR()))
		return TRUE;

/*	gchar *msg = (e2_fs_is_dir3 (path E2_ERR_NONE())) ?
		_("Cannot delete part or all of %s"):
		_("Cannot delete %s");
	e2_fs_error_local (msg, path E2_ERR_MSGL());
*/
	e2_fs_error_local (_("Cannot delete %s"), localpath E2_ERR_MSGL());
	E2_ERR_CLEAR
	return FALSE;
}
//programs whose contents are used for overwriting
typedef struct
{
	gchar *dir;		//absolute path, localised
	GPtrArray *names;	//localised names of the items in dir
} E2_WipeSource;

/**
@brief get an unused random name for @a localpath, in the same directory
The directory isn't changed because the item is going to be deleted there, so
that's writable, and nothing needs to be copied to another filesystem
@param localpath absolute path of item to be processed, localised string

@return newly-allocated path string (localised), or NULL if nothing suitable is found
*/
static gchar *_e2_task_backend_wipe_path (VPATH *localpath)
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
static gboolean _e2_task_backend_wipe_item (VPATH *localpath, mode_t mode E2_ERR_ARG())
{
	//rename item (which changes its ctime to now)
	gchar *newpath = _e2_task_backend_wipe_path (localpath);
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
static void _e2_task_backend_wipe_source (E2_WipeSource *source)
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
static void _e2_task_backend_wipe_clear (E2_WipeSource *source)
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
static void _e2_task_backend_wipe_fill (E2_WipeSource *source, guchar *buffer,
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
static gboolean _e2_task_backend_wipe_file (VPATH *localpath)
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
	E2_WipeSource source;
	const gsize buffersize = 256 * 1024;
	guchar *buffer = g_malloc (buffersize);
	guint64 remaining = (guint64) sb.st_size;
	_e2_task_backend_wipe_source (&source);

	while (remaining > 0)
	{
		gsize size = MIN (remaining, buffersize);
		_e2_task_backend_wipe_fill (&source, buffer, size);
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
			_e2_task_backend_wipe_fill (&source, buffer, extra);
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

	_e2_task_backend_wipe_clear (&source);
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
gboolean e2_task_backend_wipe (VPATH *localpath, mode_t mode E2_ERR_ARG())
{
	if (S_ISREG (mode) && !_e2_task_backend_wipe_file (localpath))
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
	return _e2_task_backend_wipe_item (localpath, mode E2_ERR_SAMEARG());
}
/**
@brief change permissions of item @a path to @a mode

Only an item's owner (as judged by the effective uid of the process) or a
privileged user, can change item permissions. Symlinks are never changed, nor
(unless explicitly included in the process) are link targets.
If invoked on a non-dir, or a dir without recursion, it is processed here.
If recursion is invoked on a dir, a treewalk function is invoked. By that, all
nested dir access permissons will be set to include x, non-dir items will be
have their new permissions set when they are 'reported'. Finally, here, dirs
will be set to their proper permissions (bottom-up order) at the end of the process.
Recursive chmod works on the host filesystem only.
Error messages expect BGL open
@param localpath data including localised string, absolute path of item to process
@param optype enumerator for the type of operation - set add or remove
@param opmode permissions flags to be set, added or removed
@param recurse code for recurse type (ignored if @a path is not a dir)
@return TRUE if operation succeeds
*/
gboolean e2_task_backend_chmod (VPATH *localpath, E2_ChmodType optype,
	mode_t opmode, E2_RecurseType recurse)
{
	E2_ChmodData data;
	struct stat statbuf;
	E2_ERR_DECLARE

	if (recurse != E2_RECURSE_NONE)
	{
		//decide whether src is a dir or not
		if (e2_fs_stat (localpath, &statbuf E2_ERR_PTR()))  //looks _through_ links
		{
			//abort if we can't find the item
			e2_fs_error_local (_("Cannot get current data for %s"), localpath E2_ERR_MSGL());
			E2_ERR_CLEAR
			return FALSE;
		}
		if (S_ISDIR (statbuf.st_mode))
		{	//recursive chmod
			//park parameters where they can be accessed by helpers
#ifdef E2_VFS
			data.operr = &E2_ERR_NAME;
#endif
			data.continued_after_problem = FALSE;
			data.scope = recurse;
			_e2_task_backend_parse_mode (optype, opmode, &data);
			//no processed dirs yet
			data.dirdata = NULL;

			gboolean retval = e2_fs_tw (localpath, _e2_task_twcb_chmod, &data, -1,
				//flags for: cb-errors, no thru-links, this filesystem only, breadth-first
#ifdef E2_VFS
				E2TW_XERR |
#endif
				E2TW_MOUNT | E2TW_PHYS E2_ERR_PTR());

			//cleanups mostly done in twcb, but there may have been a DNR fix,
			//or an error which aborted the walk
			if (data.dirdata != NULL)
			{	//change/revert dir permissions, LIFO (=bottom-up) order
#ifdef E2_VFS
				VPATH fixdata;
				fixdata.spacedata = localpath->spacedata;
#endif
				GList *member;
				for (member = g_list_last (data.dirdata); member != NULL; member = member->prev)
				{
					E2_ERR_CLEAR	//should really not do this, but use E2_ERR_NONE arg after any error happens
					E2_DirEnt *dirfix = member->data;
#ifdef E2_VFS
					fixdata.path = dirfix->path;
					if (!_e2_task_backend_chmod1 (&fixdata, dirfix->mode E2_ERR_PTR()))
#else
					if (!_e2_task_backend_chmod1 (dirfix->path, dirfix->mode E2_ERR_PTR()))
#endif
						data.continued_after_problem = TRUE;
					g_free (dirfix->path);
					DEALLOCATE (E2_DirEnt, dirfix);
				}
				g_list_free (data.dirdata);
			}

			if (data.continued_after_problem)
			{
				e2_fs_error_simple (_("Cannot change permission(s) of all of %s"), localpath);
				retval = FALSE;
			}
#ifdef E2_VFS
			if (!retval)
			{
				E2_ERR_CLEAR
			}
#endif
			return retval;
		}
		else //not dir, handle without recurse
			recurse = E2_RECURSE_NONE;
	}
	if (recurse == E2_RECURSE_NONE)
	{
		//get current mode
		if (e2_fs_lstat (localpath, &statbuf E2_ERR_PTR()))  //no link pass-thru
		{
			e2_fs_error_local (_("Cannot get current permissions of %s"), localpath E2_ERR_MSGL());
			E2_ERR_CLEAR
			return FALSE;
		}
		if (S_ISLNK (statbuf.st_mode))
		{
			return FALSE;	//link permissions can't be changed
		}
		//decode the mode masks
		_e2_task_backend_parse_mode (optype, opmode, &data);
		//get new mode
		mode_t new_mode = ((statbuf.st_mode & data.clearmask) | data.setmask) & ALLPERMS;
		if (_e2_task_backend_chmod1 (localpath, new_mode E2_ERR_PTR()))
			return TRUE;
		E2_ERR_CLEAR
	}
	return FALSE; //warning prevention only
}
/**
@brief change ownership of item @a localpath to @a owner_id and @a group_id

If invoked on a non-dir, or a dir without recursion, it is processed
here. If recursion is invoked on a dir, a ntfw funtion is invoked.
By that, all nested dir access permissons will be set (breadth-first walk)
to include x, non-dir items will be have their new permissions set when
they are 'discovered'. Finally, here, dirs will be reverted to their proper
permissions (bottom-up order) at the end of the process
Recursive chown works on the host filesystem only.
Links are not affected, their target is processed. (CHECKME ok??)
Only an item's owner (as judged by the effective uid of the process)
or a privileged user, can change item permissions.
Assumes BGL is open
@param localpath data including localised string, absolute path of item to process
@param owner_id uid to be applied
@param group_id gid to be applied
@param recurse_dirs TRUE to recurse (ignored if @a path is not a dir)
@return TRUE if the operation succeeds
*/
gboolean e2_task_backend_chown (VPATH *localpath, uid_t owner_id,
	gid_t group_id, gboolean recurse_dirs)
{
	struct stat statbuf;
	E2_ERR_DECLARE
//	if (e2_fs_stat (path, &statbuf E2_ERR_PTR()))  //looking _through_ links
	if (e2_fs_lstat (localpath, &statbuf E2_ERR_PTR()))  //_not_ looking through links
	{
		e2_fs_error_local (_("Cannot get current data for %s"), localpath E2_ERR_MSGL());
		E2_ERR_CLEAR
		return FALSE;
	}
	if (recurse_dirs)
	{
		//decide whether or not item is dir
		if (S_ISDIR (statbuf.st_mode))
		{	//dir
			//park the data where they can be accessed by the helper
			E2_ChownData data;
#ifdef E2_VFS
			data.operr = &E2_ERR_NAME;
#endif
			data.continued_after_problem = FALSE;
			data.new_uid = owner_id;
			data.new_gid =  group_id;
			data.dirdata = NULL;

			gboolean retval = e2_fs_tw (localpath, _e2_task_twcb_chown, &data, -1,
			//flags for: cb-errors, fix-DNR, breadth-first, this filesystem only, no link pass-thru
#ifdef E2_VFS
				E2TW_XERR |
#endif
				E2TW_FIXDIR | E2TW_MOUNT | E2TW_PHYS E2_ERR_PTR());

			//cleanups mostly done in twcb, but there may have been a DNR fix,
			//or an error which aborted the walk
			if (data.dirdata != NULL)
			{	//chmod and revert all dirs' permissions, LIFO order
#ifdef E2_VFS
				VPATH fixdata;
				fixdata.spacedata = localpath->spacedata;
#endif
				GList *member;
				for (member=g_list_last (data.dirdata); member!=NULL; member=member->prev)
				{
					E2_DirEnt *dirfix = member->data;
#ifdef E2_VFS
					fixdata.path = dirfix->path;
					if (!_e2_task_backend_chown1 (&fixdata, &statbuf, owner_id, group_id E2_ERR_PTR()))
#else
					if (!_e2_task_backend_chown1 (dirfix->path, &statbuf, owner_id, group_id E2_ERR_PTR()))
#endif
					{
						data.continued_after_problem = TRUE;
						//prevent duplication of error
#ifdef E2_VFS
						_e2_task_backend_chmod1 (&fixdata, dirfix->mode E2_ERR_NONE());
#else
						_e2_task_backend_chmod1 (dirfix->path, dirfix->mode E2_ERR_NONE());
#endif
					}
#ifdef E2_VFS
					else if (!_e2_task_backend_chmod1 (&fixdata, dirfix->mode E2_ERR_PTR()))
#else
					else if (!_e2_task_backend_chmod1 (dirfix->path, dirfix->mode E2_ERR_PTR()))
#endif
					{
						E2_ERR_CLEAR
						data.continued_after_problem = TRUE;	//FIXME a more helpful message from this
					}
					g_free (dirfix->path);
					DEALLOCATE (E2_DirEnt, dirfix);
				}
				g_list_free (data.dirdata);
			}

			if (data.continued_after_problem)
			{
				e2_fs_error_simple (_("Cannot change ownership of all of %s"), localpath);
				retval = FALSE;
			}
#ifdef E2_VFS
			if (!retval)
			{
				E2_ERR_CLEAR
			}
#endif
			return retval;
		}
		else	//not dir, ignore the recurse flag
			recurse_dirs = FALSE;
	}
	if (!recurse_dirs)
	{
		return (_e2_task_backend_chown1 (localpath, &statbuf, owner_id, group_id E2_ERR_NONE()));
	}
	return FALSE;  //this can never happen, but it prevents warning
}

/**
@brief perform the default action for a specfied item

If no default action exists, the user is invited to create one
No thread-protection is done here or downstream, the caller must handle that
if needed.

@param localpath data including localised string, absolute or relative path of the item to be 'opened'
@param ask TRUE to invite user to choose some actions

@return TRUE if the operation succeeded
*/
gboolean e2_task_backend_open (VPATH *localpath, gboolean ask)
{
//	printd (DEBUG, "e2_task_backend_open ()");
	gboolean addpath, retval, exec;
	gint res;
	gchar *command, *ext, *freeme, *utf, *usepath, *base = NULL;
	//sometimes eg if filelist refresh is still underway, the CWD is not set
	//to active pane dir, so always prepend that if no other dir is nominated
	//and if not just activating updir-entry
#ifdef E2_VFS
	VPATH tdata;
#endif

	usepath = VPSTR (localpath);
	if (g_path_is_absolute (usepath) || !strcmp (usepath, ".."))
		addpath = FALSE;
	else
	{
		usepath = e2_utils_dircat (curr_view, usepath, TRUE);
		addpath = TRUE;
	}

	utf = F_FILENAME_FROM_LOCALE (usepath);	//not DISPLAY

/*	localpath = g_strdup (localpath);
don't need real path yet
#ifdef E2_VFS
	//checking a virtual dir in the process of being mounted may cause bad delay
	//so we fake a rough guess at what is intended ...
	//FIXME how ?? (also needed in _e2_pane_change_dir())
	printd (DEBUG, "NEED fake check whether %s is a link", path);
	E2_ERR_DECLARE
#endif
	if (e2_fs_walk_link (&path E2_ERR_NONE()))	//if item is a link, get target path
	{
		if (!g_path_is_absolute (path))
		{
			//FIXME a returned relative path is relative to some part of old path ?
//E2_VFSTMPOK
			freeme = F_FILENAME_TO_LOCALE (curr_view->dir);
			base = path;
			path = e2_utils_strcat (freeme, path);
			F_FREE (freeme);
			g_free (base);
		}
	}
*/

#ifdef E2_VFS
	tdata.path = usepath;
	tdata.spacedata = localpath->spacedata;
	//checking a virtual dir in the process of being mounted may cause bad delay
	//so we fake a rough guess at what is intended ...
	//FIXME how ?? (also needed in _e2_pane_change_dir())
	printd (DEBUG, "NEED fake check whether %s is a directory", usepath);
	if (
	//	1 ||
		e2_fs_is_dir3 (&tdata E2_ERR_NONE()))
#else
	if (e2_fs_is_dir3 (usepath))
#endif
	{
		exec = FALSE;	//no special treatment for dirs
		freeme = ext = g_strconcat (".", _("<directory>"), NULL);
	}
	else
	{
//	printd (DEBUG, "check '%s' for executable", path);
		exec = e2_fs_is_exec2 (
#ifdef E2_VFS
			&tdata E2_ERR_NONE());
#else
			usepath E2_ERR_NONE());
#endif
		freeme = NULL; //not a constructed extension, no free needed
		base = g_path_get_basename (utf);
/*		//FIXME generalise detection of hidden items
		if (!e2_fs_is_hidden (&tdata, E2_ERR_NONE()))
			ext = base; //look for extension from 1st byte
//USELESS else if (*base != '.')
//			ext = base;
//UNREAL else if (*base == '\0')
//			ext = base;
		else // *base == '.', a *NIX-kind of hidden file
			ext = base + sizeof (gchar); //look for extension from 2nd byte
*/
		ext = (*base == '.') ? base + sizeof (gchar) : base;
		ext = strchr (ext, '.');
	}

	if (ext == NULL //no extension (".<none>" can apply to one type only, probably executables)
		|| *(ext + sizeof (gchar)) == '\0')
	{
		if (exec)	//executable non-dir
		{
/*			if (!strcmp (dir, ".")
				&& ! g_str_has_prefix (path, E2_COMMAND_PREFIX))
					command = g_strdup_printf ("%s%s", E2_COMMAND_PREFIX, utf);
			else
				command = path;
			res = e2_command_run (command, E2_COMMAND_RANGE_DEFAULT, ?
#ifdef E2_COMMANDQ
			, TRUE
#endif
			);
			if (command != path)
				g_free (command);
*/
			//FIXME better aesthetic, shorten the command string where appropriate
			command = e2_command_quote_name (utf, '\0');
			res = e2_command_run (command, E2_COMMAND_RANGE_DEFAULT, app.main_window
#ifdef E2_COMMANDQ
			, TRUE
#endif
			);
			g_free (command);
			retval = (res == 0);
		}
		else if (e2_fs_is_text (
#ifdef E2_VFS
			&tdata E2_ERR_NONE()))
#else
			usepath))
#endif
		{
			retval = e2_task_backend_view (
#ifdef E2_VFS
			&tdata);
#else
			usepath);
#endif
		}
		else //non-exec && non-text
		{
			if (ask)
			{
				res = e2_filetype_dialog_create (
#ifdef E2_VFS
				 &tdata, FALSE, FALSE, FALSE); //enter command or view
#else
				 usepath, FALSE, FALSE, FALSE); //enter command or view
#endif
				retval = (res == E2_TYPE_HANDLED);
			}
			else
				retval = FALSE;
		}
	}
	else // the file has an extension of some sort
	{
		gchar *action, *real_action;
		do
		{
			ext += sizeof (gchar);	//skip the . prefix
			action = e2_filetype_get_default_action (ext);
			if (action != NULL)
			{
				real_action = strchr (action, '@');
				if (real_action != NULL)
					real_action++;
				else
					real_action = action;
				//user may have prepended "./" to command, but we don't need
				//that cuz we use absolute path
				if (exec && g_str_has_prefix (real_action, E2_COMMAND_PREFIX))
					real_action += 2;	//sizeof (E2_COMMAND_PREFIX);	//skip leading ascii chars
				//interpret <system default> if relevant
				gchar *sys = e2_task_system_command (real_action, usepath);
				if (sys != NULL)
				{
					g_free (action);
					action = sys;
					real_action = action;
				}

				if (exec)	//exec as well as extension
				{
					if (ask
						//hack to exclude valid exec extension like .sh
						&& (!(g_str_has_prefix (real_action, "%f")
						   || g_str_has_prefix (real_action, "%%f")
						   || g_str_has_prefix (real_action, "%p")
						   || g_str_has_prefix (real_action, "%%p"))))
					{
#ifdef E2_VFS
						res = e2_filetype_dialog_create (&tdata, FALSE, TRUE, FALSE);
#else
						res = e2_filetype_dialog_create (usepath, FALSE, TRUE, FALSE);
#endif
						if (res == E2_TYPE_CANCELLED || res == E2_TYPE_HANDLED)
						{
							retval = (res == E2_TYPE_HANDLED);
							g_free (action);
							break;
						}
					}
				}
				//not exec, or not ask, or exec+ask but user chose default action
				command = e2_utils_get_item_command (real_action, utf);
				res = e2_command_run (command, E2_COMMAND_RANGE_DEFAULT, app.main_window
#ifdef E2_COMMANDQ
				, TRUE
#endif
				);
				g_free (command);
				retval = (res == 0);
				g_free (action);
				break;
			}
		} while ((ext = strchr (ext, '.')) != NULL);

		if (ext == NULL) //extension not recognised
		{
			if (exec)	//just execute it
			{
/*				dir = g_path_get_dirname (path);
				if (!strcmp (dir, ".")
					&& ! g_str_has_prefix (path, E2_COMMAND_PREFIX))
						command = g_strdup_printf ("%s%s", E2_COMMAND_PREFIX, utf);
				else
					command = path;
				res = e2_command_run (command, E2_COMMAND_RANGE_DEFAULT, ?
#ifdef E2_COMMANDQ
				, TRUE
#endif
				);
				g_free (dir);
				if (command != path)
					g_free (command);
*/
				command = e2_command_quote_name (utf, '\0');
				res = e2_command_run (command, E2_COMMAND_RANGE_DEFAULT, app.main_window
#ifdef E2_COMMANDQ
				, TRUE
#endif
				);
				g_free (command);
				retval = (res == 0);
			}
			else if (ask)
			{
#ifdef E2_VFS
				res = e2_filetype_dialog_create (&tdata, TRUE, FALSE, TRUE); //enter filetype, command or view
#else
				res = e2_filetype_dialog_create (usepath, TRUE, FALSE, TRUE); //enter filetype, command or view
#endif
				retval = (res == E2_TYPE_HANDLED);
			}
			else
				retval = FALSE;
		}
	}

	//The conversion may alias usepath; resolve ownership before freeing it.
	F_FREE (utf, usepath);
	if (addpath)
		g_free (usepath);
	if (freeme != NULL)
		g_free (freeme);
	if (base != NULL)
		g_free (base);

	return retval;
}
/**
@brief open text file @a localpath using internal or external viewer
This does no mutex management, so that must be handled by the caller.
@param localpath localised string, path of file to be viewed
@return TRUE if the viewer task was completed successfully
*/
gboolean e2_task_backend_view (VPATH *localpath)
{
	if (e2_option_bool_get ("use-external-viewer"))
	{
		gchar *viewer = e2_option_str_get ("command-viewer");
		if (*viewer != '\0')
		{
			gchar *utf = F_FILENAME_FROM_LOCALE (VPSTR (localpath));
			gchar *command = e2_utils_get_item_command (viewer, utf);
			gint res = e2_command_run (command, E2_COMMAND_RANGE_DEFAULT, curr_view->treeview
#ifdef E2_COMMANDQ
			, TRUE
#endif
			);
			F_FREE (utf, VPSTR (localpath));
			g_free (command);
			return (res == 0);
		}
		else
			return FALSE;
	}
	else
		return (e2_view_dialog_create (localpath));
}
