/* $Id: e2p_foreach.c 2840 2013-10-24 10:02:23Z tpgww $

Copyright (C) 2003-2017 tooar <tooar@emelfm2.net>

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
@file plugins/e2p_foreach.c
@brief plugin for running a command on each selected item, individually
*/

#include "emelfm2.h"
#include <string.h>
#include "e2_plugins.h"
#include "e2_task.h"
#include "e2_dialog.h"
#include "e2_filestore.h"

//signature component, must match 'core' of this file name and likewise for corresponding icon file name 
#define ANAME "foreach"

static PluginIface iface;

/**
@brief run a command on each selected item
This is called from a "run immediately" task thread
@param qed pointer to action data for the task

@return TRUE if task completed successfully, else FALSE
*/
static gboolean _e2p_foreachQ (E2_ActionTaskData *qed)
{
	gint res;
	guint count;
	gboolean retval = TRUE;
	gchar *this_cmd, *utf;
	gchar *each_cmd = (gchar *) qed->rt_data;
	gchar *utfd = F_FILENAME_FROM_LOCALE (qed->currdir);
	GString *fullpath = g_string_sized_new (PATH_MAX+NAME_MAX);
	GPtrArray *names = qed->names;
	E2_SelectedItemInfo **iterator = (E2_SelectedItemInfo **) names->pdata;

	e2_filestore_disable_refresh ();

	for (count = 0; count < names->len; count++, iterator++)
	{
		utf = F_FILENAME_FROM_LOCALE ((*iterator)->filename);
		g_string_printf (fullpath, "%s%s", utfd, utf);  //separator comes with dir
		this_cmd = e2_utils_replace_name_macros (each_cmd, fullpath->str);
		if (this_cmd != each_cmd)
		{
			CLOSEBGL
			res = e2_command_run (this_cmd, E2_COMMAND_RANGE_DEFAULT, curr_view->treeview
#ifdef E2_COMMANDQ
			, TRUE
#endif
			);
			OPENBGL
			g_free (this_cmd);
		}
		else
			res = 1;	//no replacement of maccro in each_cmd, force error, quit

		F_FREE (utf, (*iterator)->filename);
		if (res != 0)
		{
			//FIXME advise user
			retval = FALSE;
			break;
		}
	}

	e2_filestore_enable_refresh ();

	F_FREE (utfd, qed->currdir);
	g_string_free (fullpath, TRUE);

	return retval;
}
/**
@brief initiate repeated command from action data or user choice
This action takes its command from action runtime data, or if the latter is
NULL, will ask for the command here
@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE if action was initiated, else FALSE
*/
static gboolean _e2p_foreach (gpointer from, E2_ActionRuntime *art)
{
	DialogButtons result;
	gchar *each_command;

	if (art->data == NULL)
	{	//we don't yet know what to run for each item
		result = e2_dialog_line_input (_("repeat action"),
			_("Action to run for each selected item:"),
			"", 0, FALSE, &each_command);
		//a blank entry will not return OK
	}
	else
	{	//the action has been initiated from the commandline
		each_command = g_strdup ((gchar *)art->data);
		result = OK;
	}

	if (result == OK)
	{
		//FIXME support macros other than with english letters
		if (strstr (each_command, "%f") == NULL && strstr (each_command, "%p") == NULL)
		{
			gchar *freeme = each_command;
			each_command = g_strconcat (each_command, " %f", NULL);
			g_free (freeme);
		}
		//specify the items here, as we do NOT want the command to be considered
		//as names of items !
		GPtrArray *names = e2_fileview_get_selected (curr_view);
		gboolean success = (names != NULL);
		if (success)
		{
			E2_ActionRuntime taskart = *art;
			taskart.data = each_command;	//this will be copied
			success = e2_task_run_task_custom (E2_TASK_FOREACH, &taskart, from,
				_e2p_foreachQ, NULL,
				D_FILENAME_TO_LOCALE (curr_view->dir),
				D_FILENAME_TO_LOCALE (other_view->dir), names, TRUE);
		}
		g_free (each_command);
		return success;
	}
	return FALSE;
}

/**
@brief plugin initialization function, called by main program

@param mode flags enumerating what sort of init to perform

@return Plugin*, with refcount 1 if @a mode included runtime setup and that succeeded
*/
Plugin *init_plugin (E2PInit mode)
{
	PLUGINIT_ONE_START(_A(6),_("foreach"),_e2p_foreach,
		_("For _each.."),
		_("Execute an entered command on each selected item separately"),
		"plugin-"ANAME E2ICONTB)

	if (pa->action != NULL)
		pa->action->exclude |= E2_ACTION_INCLUDE_COMMAND;

	PLUGINIT_ONE_END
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
