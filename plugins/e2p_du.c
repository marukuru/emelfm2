/* $Id: e2p_du.c 3091 2015-08-25 07:06:10Z tpgww $

Copyright (C) 2003-2017 tooar <tooar@emelfm2.net>
Portions copyright (C) 1999 Michael Clark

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
@file plugins/e2p_du.c
@brief plugin for determining the disk usage of selected items
*/

#include "emelfm2.h"
//#include <unistd.h>
#include <dirent.h>
#include <string.h>
#include <fnmatch.h>
#include <sys/stat.h>
#include "e2_filestore.h"
#include "e2_plugins.h"

//unit of stat.st_blocks, which is not related to stat.st_blksize
#ifndef S_BLKSIZE
# define S_BLKSIZE 512
#endif

//signature component, must match 'core' of this file name and likewise for corresponding icon file name 
#define ANAME "du"

// binary factor
#define BFAC 1024.0
#define BFAC2 1048576.0
#define BFAC3 1073741824.0

typedef struct _E2_Du
{
	guint64 total;
	guint64 files;
	guint64 dirs;
	gboolean hidden;
} E2_Du;

//what to count, collected when the action is initiated because the displayed
//items may be gone when it's their turn
typedef struct _E2_DuJob
{
	gchar *localdir;	//path of the directory containing the items, with trailer, localised string
	GPtrArray *names;	//localised names of the items
	gchar *pattern;		//UTF-8 string which was matched to get the names, or NULL if they were selected
	E2_ListChoice pane;	//PANE1 or PANE2
	E2_OutputTabRuntime *tab;	//tab for the result
} E2_DuJob;

static PluginIface iface;

/**
@brief append a description of @a total to @a text
@param text the string to be updated
@param total number of bytes
@param unit number of bytes in the unit to be used
@param decimals number of decimal places to show, except when less than 10 units,
 which are shown with 3, or more than 999, with none
@param name translated name of the unit

@return
*/
static void _e2p_du_append_size (GString *text, guint64 total, gdouble unit,
	gint decimals, const gchar *name)
{
	gdouble count = total / unit;
	if (count < 999.5)
		g_string_append_printf (text, "%.*f %s", (count < 10) ? 3 : decimals,
			count, name);
	else
	{
		gchar *number = e2_utils_get_number_string ((guint64) (count + 0.5));
		g_string_append_printf (text, "%s %s", number, name);
		g_free (number);
	}
}
/**
@brief get the disk space actually used for the content of an item
Neither unused parts of the allocated blocks nor holes in sparse files are included
@param statptr pointer to struct stat with data about the item

@return number of bytes
*/
static guint64 _e2p_du_get_size (const struct stat *statptr)
{
	guint64 allocated = (guint64) statptr->st_blocks * S_BLKSIZE;
	return MIN (allocated, (guint64) statptr->st_size);
}
/**
@brief update du counters
This is a callback for the treewalk function
Error message expects BGL to be open/off
@param localpath absolute path of item reported by the walker, localised string
@param statptr pointer to struct stat with data about @a localpath
@param status code from the walker, indicating what type of report it is
@param user_data pointer to data struct with total, files, dirs counters

@return E2TW_CONTINUE always
*/
static E2_TwResult _e2p_du_twcb (VPATH *localpath,
	const struct stat *statptr, E2_TwStatus status, E2_Du *user_data)
{
	const gchar *ptr;
	ptr = strrchr (VPSTR (localpath), G_DIR_SEPARATOR);
	if (ptr == NULL)
		ptr = VPCSTR(localpath);
	else
		ptr++;	//skip the /
	if (ITEM_ISHIDDEN (ptr))
		user_data->hidden = TRUE;

	switch (status)
	{
		case E2TW_F:	//not directory or link
		case E2TW_SL:	//symbolic link
		case E2TW_SLN:	//symbolic link naming non-existing file
			user_data->files++;
			if (statptr->st_dev > 0)	//CHECKME
				user_data->total += _e2p_du_get_size (statptr);
			break;
		case E2TW_DM:	//directory, not opened due to different file system (reported upstream)
		case E2TW_DL:	//directory, not opened due to tree-depth limit (reported upstream)
		case E2TW_DNR:	//unreadable directory (for which, error is reported upstream)
		case E2TW_DRR:	//directory now readable
		case E2TW_D:	//directory
			user_data->dirs++;
			if (statptr->st_dev > 0)	//CHECKME
				user_data->total += _e2p_du_get_size (statptr);
			break;
//		case E2TW_DP:	//dir finished
//		case E2TW_NS:	//un-stattable item (for which, error is reported upstream)
		default:
			break;
	}
	return E2TW_CONTINUE;
}
/**
@brief thread function to get the total size of items
@param job pointer to data about the items, which is cleared here
@return NULL
*/
static gpointer _e2p_du_all (E2_DuJob *job)
{
	guint i;
	guint64 total, files, dirs;
	gboolean hashidden;
	GString *text;
	E2_OutputTabRuntime *tab;
	//all counters initialized to 0
	E2_Du counters = {0};
	E2_Du *cbdata = &counters;

	e2_filestore_disable_one_refresh (job->pane);

	for (i = 0; i < job->names->len; i++)
	{
		gchar *local_path = e2_utils_strcat (job->localdir,
			(gchar *)g_ptr_array_index (job->names, i));
		//if (!
#ifdef E2_VFS
		VPATH ddata = { local_path, NULL };	//FIXME relevant spacedata
		e2_fs_tw (&ddata, _e2p_du_twcb, cbdata, -1, E2TW_PHYS E2_ERR_NONE());
#else
		e2_fs_tw (local_path, _e2p_du_twcb, cbdata, -1, E2TW_PHYS E2_ERR_NONE());
#endif
		//)
		//{
			//FIXME handle error
		//}
		g_free (local_path);
	}

	e2_filestore_enable_one_refresh (job->pane);
	total = cbdata->total;
	files = cbdata->files;
	dirs = cbdata->dirs;
	hashidden = cbdata->hidden;

	text = g_string_new(_("total size: "));

	if (total < BFAC)
	{
		gchar *number = e2_utils_get_number_string (total);
		g_string_append_printf (text, "%s %s", number, _("bytes"));
		g_free (number);
	}
	else if (total < BFAC2)
		_e2p_du_append_size (text, total, BFAC, 2, _("kilobytes"));
	else if (total < BFAC3)
		_e2p_du_append_size (text, total, BFAC2, 1, _("Megabytes"));
	else
		_e2p_du_append_size (text, total, BFAC3, 1, _("gigabytes"));

	gchar *filetext = (files == 1) ? _("file") : _("files");
	gchar *dirtext = (dirs == 1) ? _("directory") : _("directories");
	g_string_append_printf (text, "\n%s %"PRIu64" %s %s %"PRIu64" %s",
		_("in"), files, filetext, _("and"), dirs, dirtext);
	if (job->pattern != NULL)
	{
		g_string_append_printf (text, _(" named or in directories named '%s'\n"), job->pattern);
	}
	else
	{
		if (hashidden && (files > 0 || dirs > 0))
			g_string_append_printf (text, " %s\n", _("(one or more are hidden)"));
		else
			text = g_string_append_c (text, '\n');
	}

	CLOSEBGL
	//the tab may be the current one, or closed, now
	tab = (job->tab == curr_tab || g_list_find (app.tabslist, job->tab) == NULL) ?
		&app.tab : job->tab;
	e2_output_print (tab, text->str, NULL, FALSE, NULL);
	e2_output_print_end (tab, FALSE);
	OPENBGL
	g_string_free (text, TRUE);
	g_ptr_array_foreach (job->names, (GFunc) g_free, NULL);
	g_ptr_array_free (job->names, TRUE);
	g_free (job->localdir);
	g_free (job->pattern);
	DEALLOCATE (E2_DuJob, job);
	return NULL;
}
/**
@brief get the names of the items in the active pane which are to be processed
BGL must be closed, as it is when actions are run
@param localpattern localised filename-pattern (possibly-wildcarded) to be matched
 by the items, or NULL to get the selected items

@return array of localised names
*/
static GPtrArray *_e2p_du_get_names (const gchar *localpattern)
{
	GPtrArray *names = g_ptr_array_new ();
	FileInfo *info;

	if (localpattern == NULL)
	{
		GList *base, *tmp;
		base = e2_fileview_get_selected_local (curr_view, FALSE);
		for (tmp = base; tmp != NULL; tmp = tmp->next)
		{
			info = tmp->data;
			g_ptr_array_add (names, g_strdup (info->filename));
		}
		g_list_free (base);
	}
	else
	{
		//include items which are filtered out
		GtkTreeModel *mdl = GTK_TREE_MODEL (curr_view->store);
		GtkTreeIter iter;
		if (gtk_tree_model_get_iter_first (mdl, &iter))
		{
			do
			{
				gtk_tree_model_get (mdl, &iter, FINFO, &info, -1);
				//the user may have chosen to have the ".." item in the list
				if (strcmp (info->filename, "..") != 0
					//TODO display error, if that is the result
					&& fnmatch (localpattern, info->filename, FNM_PATHNAME | FNM_PERIOD) == 0)
						g_ptr_array_add (names, g_strdup (info->filename));
			} while (gtk_tree_model_iter_next (mdl, &iter));
		}
	}
	return names;
}

/**
@brief du plugin action
This creates a thread to iterate over active pane selected items to recursively determine their disk usage
Action-data may be a (UTF-8) string representing the name or wildcarded-pattern
of items to be included in the scan. In that case, non-matching directories are
not counted per se, but any matching contents are counted.

@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE
*/
static gboolean _e2p_du (gpointer from, E2_ActionRuntime *art)
{
	gchar *pattern; //file name-pattern to match

	if (art->data != NULL)
	{
		pattern = e2_utils_unquote_string ((const gchar *) art->data); //cleared in thread-func
		if (pattern != NULL)
		{
			if (G_LIKELY (strcmp (pattern, "*") != 0))
			{
#if 0
				gchar *freeme = pattern;
				//TODO make sense of macros e.g. multiple names, or a directory path
				//interpret any macros
				pattern = e2_utils_expand_macros (freeme, NULL);
				g_free (freeme);
				if (pattern == NULL)
				{
					e2_output_print_error (_("Failed to expand macros"), FALSE); //current tab
					return FALSE;
				}
				else if (pattern == GINT_TO_POINTER(1))
				{	//the user cancelled in a prompt macro
					return FALSE;
				}
				//replace ~ and $variable[s]
				freeme = pattern;
				pattern = e2_utils_replace_vars (freeme, TRUE);
				g_free (freeme);
#endif
			}
			else
			{
				g_free (pattern);
				pattern = NULL;
			}
		}
	}
	else
		pattern = NULL;

	E2_DuJob *job = ALLOCATE (E2_DuJob);
	CHECKALLOCATEDWARN (job, g_free (pattern); return FALSE;)
	gchar *localpattern = (pattern != NULL) ? D_FILENAME_TO_LOCALE (pattern) : NULL;
	job->names = _e2p_du_get_names (localpattern);
	g_free (localpattern);
	job->pattern = pattern;
	job->localdir = D_FILENAME_TO_LOCALE (curr_view->dir);
	job->pane = (curr_pane == &app.pane1) ? PANE1 : PANE2;
	job->tab = curr_tab;
#ifdef USE_GLIB2_32
	g_thread_unref (g_thread_new ("", (GThreadFunc)_e2p_du_all, job));
#else
	g_thread_create ((GThreadFunc)_e2p_du_all, job, FALSE, NULL);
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
	PLUGINIT_ONEACTION_SIMPLE (_A(6),_("du"),_e2p_du,
		_("_Disk usage"),
		_("Calculate the disk usage of selected items"),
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
