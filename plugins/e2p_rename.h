/* $Id: e2p_rename.h 3009 2014-01-21 07:09:21Z tpgww $

Copyright (C) 2005-2017 tooar <tooar@emelfm2.net>

This file is part of emelFM2.
emelFM2 is free software. You can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 3, or (at your option) any later version.

emelFM2 is distributed in the hope that it will be useful, but
WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
emelFM2; see the file GPL. If not, see http://www.gnu.org/licenses.
*/

/**
@file plugins/e2p_rename.h
@brief header for file-rename plugin
*/

#ifndef __E2P_RENAME_H__
#define __E2P_RENAME_H__

#include "emelfm2.h"
#include "e2_task.h"

//enable file-chooser button (depends on resolution of older? gtk bug
//gtk_file_chooser_button_new() always crashes in non-main thread
#define E2_RENCHOOSER

typedef enum
{
	SEARCH_ALL_P = 0,
	SEARCH_ALLACTIVE_P,
	SEARCH_ALLINACTIVE_P, //for variable namespaces
	SEARCH_CURRENT_P,
	SEARCH_OTHER_P,
	SEARCH_THIS_P,
	SEARCH_SUBDIRS_P,
	OLD_SEL_P,
	OLD_WILD_P,
	OLD_REGEX_P,
	NEW_UPPER_P,
	NEW_LOWER_P,
	NEW_THIS_P,
	CONFIRM_P,
	MAX_RENFLAGS	//no. of entries in the array
} renflag_t ;

typedef struct _E2_RenDialogRuntime
{
	GtkWidget *dialog;
	GtkWidget *directory;	// entry with text for directory to search in/from
	GtkWidget *pattern;		// entry with text for file name to search for
	GtkWidget *newpattern;	// entry with text for file name to substitute
#ifdef E2_RENCHOOSER
	GtkWidget *chooser_box;	//hbox containing chooser_button
	GtkWidget *chooser_button;	//file chooser
	gchar *chooser_startdir;	//localised path to initialize chooser
#endif
	GtkWidget *stop_button;  // button widget, remembered for changing sensitivity
	GtkWidget *start_button;  // ditto
	GtkWidget *help_button;  // ditto
	GtkWidget *active_button;
	GtkWidget *recurse_button;
	GtkWidget *wild_button;
	GSList *groups;  //list of lists of grouped toggle btns
	gboolean flags[MAX_RENFLAGS];	//options, the session-cache has those of the last-changed dialog
	gboolean working;	//TRUE while searching or renaming, which is done by the task's thread
	gboolean requested;	//TRUE when the user has asked to start renaming
	gboolean closed;	//TRUE when the user has closed the dialog
	gint abort;		//TRUE to stop searching and renaming, atomic access as it's checked without BGL
	GtkWidget *question;	//the dialog for confirmation, while an answer is expected
	gboolean norefresh;	//TRUE while refreshing is disabled
	E2_TaskStatus *status;	//store for changing queued task status
} E2_RenDialogRuntime;

#endif //ndef __E2P_RENAME_H__
