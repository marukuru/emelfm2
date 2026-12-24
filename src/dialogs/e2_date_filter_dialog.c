/* $Id: e2_date_filter_dialog.c 2815 2013-10-13 07:00:55Z tpgww $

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

#include "emelfm2.h"
//#define _XOPEN_SOURCE // required for strptime in glibc-2
#include <time.h>
#include "e2_dialog.h"
#include "e2_filestore.h"

enum
{
	MODIFIED_SINCE,
	MODIFIED_BEFORE,
	ACCESSED_SINCE,
	ACCESSED_BEFORE,
	CHANGED_SINCE,
	CHANGED_BEFORE,
	MAXDATECHOICES
};

typedef struct _E2_DtFltDlgData
{
	GtkWidget *dialog;
	GtkWidget *date_entry;
	GtkWidget *operation_combo;
	gint date_index;	//the date format array index to use
//	GtkWidget *menu_item;	//copy of pointer to clicked filters menu item
//	gboolean itemstate;
//	gboolean blocked = FALSE;	//flag to prevent toggles when not wanted
	ViewInfo *view;		//data for filtered file pane
} E2_DtFltDlgData;

static void _e2_date_filter_dialog_response_cb (GtkDialog *dialog,
	gint response, E2_DtFltDlgData *rt);

//these need to be in same order as config data/dialog date options
static const gchar *date_format [6] =
{
	"%d/%m/%Y",	//default
	"%d/%m/%Y",	//standard
	"%m/%d/%Y",	//american
	"%Y-%m-%d", //ISO
	"%x",		//localised
	"%x"		//custom, NOT value of custom-format option, which may have something odd
};

/**
@brief determine when a period which ends now has begun
Periods other than hours begin at the start of a day
@param count number of hours, days etc, the sign is ignored and 0 is treated like 1
@param period enumerator for the units of @a count

@return the time-value, or -1 if there is no such time
*/
time_t e2_date_filter_dialog_get_past_time (glong count, E2_Period period)
{
	time_t now = time (NULL);
	struct tm tm_time;
	gint day;

	//limit the count to some decades of hours, to prevent overflows
	if (count < 0)
		count = (count > -400000) ? -count : 400000;
	count = CLAMP (count, 1, 400000);

	if (period == E2_PERIOD_HOURS)
		return now - now % 60 - count * 3600;

	localtime_r (&now, &tm_time);
	//use a time which exists on all days, regardless of daylight saving
	tm_time.tm_hour = 12;
	tm_time.tm_isdst = -1;
	day = tm_time.tm_mday;
	if (period == E2_PERIOD_DAYS)
		tm_time.tm_mday -= count;
	else if (period == E2_PERIOD_MONTHS)
		tm_time.tm_mon -= count;
	else
		tm_time.tm_year -= count;
	if (mktime (&tm_time) == (time_t)-1)
		return (time_t)-1;
	if (period != E2_PERIOD_DAYS && tm_time.tm_mday != day)
		//the month is too short, revert to its last day
		tm_time.tm_mday = 0;
	tm_time.tm_sec = 0;
	tm_time.tm_min = 0;
	tm_time.tm_hour = 0;
	tm_time.tm_isdst = -1;
	return mktime (&tm_time);
}
/**
@brief determine time value according to absolute or relative @a datestring
@param datestring user-entered UTF-8 string to parse, a date with or without
 a time after it, or a description of a past period like "2 hours"
@param date_index relevant index (0-5) for date_format[] strings

@return the time-value corresponding to @a datestring, or -1 upon error
*/
time_t e2_date_filter_dialog_get_time (const gchar *datestring, gint date_index)
{
	struct tm tm_time;
	memset (&tm_time, 0, sizeof (tm_time));
	gchar *local = e2_utf8_to_locale (datestring);
	const gchar *s = strptime (local, date_format[date_index], &tm_time);
	if (s != NULL)
	{
		s += strspn (s, " ");
		if (*s != '\0')
		{
			const gchar *t = strptime (s, "%H:%M:%S", &tm_time);
			s = (t != NULL) ? t : strptime (s, "%H:%M", &tm_time);
			if (s != NULL)
				s += strspn (s, " ");
		}
	}
	gboolean absolute = (s != NULL && *s == '\0');
	g_free (local);
	if (absolute)
	{
		tm_time.tm_isdst = -1;	//find out whether daylight saving is effective then
		return mktime (&tm_time);
	}

	//FIXME this is too crude for parsing relative dates
	//in some languages, the plural doesn't include the singular
	const gchar *names[][2] =
	{	//same order as E2_Period
		{ _("hour"), _("hours") },
		{ _("day"), _("days") },
		{ _("month"), _("months") },
		{ _("year"), _("years") },
	};
	guint i;
	for (i = 0; i < G_N_ELEMENTS (names); i++)
	{
		if (strstr (datestring, names[i][0]) != NULL
			|| strstr (datestring, names[i][1]) != NULL)
		{
			//find 1st digit
			const gchar *d = datestring;
			while (*d != '\0' && !g_ascii_isdigit (*d)) d++;
			return e2_date_filter_dialog_get_past_time (strtol (d, NULL, 10), i);
		}
	}
	return (time_t)-1;
}
/**
@brief create a string describing @a when, in a form that's suitable for e2_date_filter_dialog_get_time()
@param when the time-value to describe
@param date_index relevant index (0-5) for date_format[] strings

@return newly-allocated UTF-8 string, with a time after the date unless that's the start of a day
*/
gchar *e2_date_filter_dialog_get_string (time_t when, gint date_index)
{
	struct tm tm_time;
	gchar *date = e2_utils_get_time_string (date_format[date_index], when);
	if (localtime_r (&when, &tm_time) != NULL
		&& (tm_time.tm_hour != 0 || tm_time.tm_min != 0))
	{
		gchar *clock = e2_utils_get_time_string ("%H:%M", when);
		gchar *both = g_strconcat (date, " ", clock, NULL);
		g_free (date);
		g_free (clock);
		return both;
	}
	return date;
}

/*static void _e2_date_filter_dialog_item_toggle_cb (void)
{
	gulong handler = g_signal_handler_find (menu_item, G_SIGNAL_MATCH_FUNC,
		0, 0, NULL, e2_date_filter_dialog_create_cb, NULL);
	NEEDCLOSEBGL
	g_signal_handler_block (menu_item, handler);
	gtk_check_menu_item_set_active (GTK_CHECK_MENU_ITEM (menu_item), !itemstate);
	g_signal_handler_unblock (menu_item, handler);
	NEEDOPENBGL
}
*/
/**
@brief start filtering in accord with the current contents of the dialog
@param data pointer to dialog data struct

@return FALSE if the date is invalid, in which case nothing is changed
*/
static gboolean _e2_date_filter_dialog_ok (E2_DtFltDlgData *data)
{
	const gchar *text = gtk_entry_get_text (GTK_ENTRY (data->date_entry));
	time_t when = e2_date_filter_dialog_get_time (text, data->date_index);
	if (when == (time_t)-1)
	{
		gchar *msg = g_strdup_printf (_("Cannot interpret date-time %s"), text);
		e2_output_print_error (msg, TRUE);
		return FALSE;
	}
	data->view->date_filter.time = when;

	gint index = gtk_combo_box_get_active (GTK_COMBO_BOX (data->operation_combo));
	//see below for the strings provided to the combo
	switch (index)
	{
		case ACCESSED_SINCE:
			data->view->date_filter.op = GT;
			data->view->date_filter.time_type = ATIME;
			break;
		case ACCESSED_BEFORE:
			data->view->date_filter.op = LT;
			data->view->date_filter.time_type = ATIME;
			break;
		case MODIFIED_SINCE:
			data->view->date_filter.op = GT;
			data->view->date_filter.time_type = MTIME;
			break;
		case MODIFIED_BEFORE:
			data->view->date_filter.op = LT;
			data->view->date_filter.time_type = MTIME;
			break;
		case CHANGED_SINCE:
			data->view->date_filter.op = GT;
			data->view->date_filter.time_type = CTIME;
			break;
		case CHANGED_BEFORE:
			data->view->date_filter.op = LT;
			data->view->date_filter.time_type = CTIME;
			break;
		default:
			break;
	}

	//  if (! itemstate)
	 //we're staying filtered, so re-toggle the menu item
	//	_e2_date_filter_dialog_item_toggle_cb ();
	//and conform the cached copy
	data->view->date_filter.active = TRUE;

	//show the results
	if (index > -1)
	{
		e2_toolbar_toggle_filter_button (data->view);
		e2_fileview_refilter_list (data->view);
#ifdef E2_STATUS_DEMAND
	    if (data->view == curr_view)
		{
BGL?		OPENBGL
			e2_window_update_status_bar (NULL);
			CLOSEBGL
		}
#endif
	}
	return TRUE;
}
/**
@brief cleanup during the destruction of the view related to a dialog
@param object UNUSED the view-related object being destroyed
@param rt pointer to data struct for the dialog
@return
*/
static void _e2_date_filter_dialog_destroy_cb (
#ifdef USE_GTK3_0
	GtkWidget *object,
#else
	GtkObject *object,
#endif
	E2_DtFltDlgData *rt)
{
	g_signal_handlers_disconnect_by_func ((gpointer)rt->dialog,
		_e2_date_filter_dialog_response_cb, rt); //no double-handling
	_e2_date_filter_dialog_response_cb (GTK_DIALOG (rt->dialog), 0, rt);
}
/**
@brief dialog response callback

@param dialog the permissions-dialog
@param response the response for the clicked button
@param rt pointer to dialog data struct

@return
*/
static void _e2_date_filter_dialog_response_cb (GtkDialog *dialog,
	gint response, E2_DtFltDlgData *rt)
{
	NEEDCLOSEBGL

	switch (response)
	{
		case E2_RESPONSE_APPLY:
			if (!_e2_date_filter_dialog_ok (rt))
			{	//leave the dialog open, for correction of the date
				gtk_widget_grab_focus (rt->date_entry);
				NEEDOPENBGL
				return;
			}
			gtk_widget_hide (rt->dialog);
			break;
		case E2_RESPONSE_REMOVE:
			//update the cached copy of the state
			rt->view->date_filter.active = FALSE;
			gtk_widget_hide (rt->dialog);
			//show the results
			e2_toolbar_toggle_filter_button (rt->view);
			e2_fileview_refilter_list (rt->view);
#ifdef E2_STATUS_DEMAND
		    if (rt->view == curr_view)
            {
			    OPENBGL
			    e2_window_update_status_bar (NULL);
			    CLOSEBGL
            }
#endif
			break;
		default:
			//the menu item will be re-toggled when dialog is destroyed ??
			break;
	}
	g_signal_handlers_disconnect_by_func ((gpointer)rt->view->treeview,
		_e2_date_filter_dialog_destroy_cb, rt);
	gtk_widget_destroy (rt->dialog);
	
	NEEDOPENBGL

	DEALLOCATE (E2_DtFltDlgData, rt);
}
/**
@brief handle activation (<Return> keypresses) in the query entry

@param entry UNUSED the entry widget for the combo box
@param data pointer to dialog data struct
@return
*/
static void _e2_date_filter_dialog_activated_cb (GtkEntry *entry,
	E2_DtFltDlgData *data)
{
	_e2_date_filter_dialog_response_cb (GTK_DIALOG (data->dialog),
		E2_RESPONSE_APPLY, data);
}
/**
@brief create file date filter dialog

The state of @a item when it arrives here is opposite to that shown in the menu,
when clicked

@param item the activated item in the filters menu
@param view data structure for the view to which the file list belongs

@return
*/
void e2_date_filter_dialog_create_cb (GtkCheckMenuItem *item, ViewInfo *view)
{
	GtkWidget *hbox;
	gchar *utf;
	gint index;
	E2_Button no_btn;
	E2_DtFltDlgData *rt = ALLOCATE (E2_DtFltDlgData);
	CHECKALLOCATEDWARN (rt, return;);
	rt->view = view;

	//save local copies, for later use in other functions
//	rt->menu_item = item;
//	rt->itemstate = gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM (item));

	NEEDCLOSEBGL

	rt->dialog = e2_dialog_create (_("date filter"), NULL, (ResponseFunc)_e2_date_filter_dialog_response_cb, rt, _("Display only the items:"));
	hbox = e2_widget_add_box (
#ifdef USE_GTK2_14
		gtk_dialog_get_content_area (GTK_DIALOG (rt->dialog)),
#else
		GTK_DIALOG (rt->dialog)->vbox,
#endif
		TRUE, E2_PADDING, FALSE, FALSE, E2_PADDING);

	rt->operation_combo = e2_combobox_add (hbox, FALSE, 0, NULL, NULL, NULL,
		E2_COMBOBOX_MENU_STYLE);
	//don't change the order of these - index value is used below and in callback
	gchar *date_choices [MAXDATECHOICES] = {
		_("modified since"), _("modified before"), _("accessed since"),
		_("accessed before"), _("changed since"), _("changed before") };
	e2_combobox_append_history_counted (rt->operation_combo, MAXDATECHOICES,
		date_choices);
	switch (view->date_filter.time_type)
	{
		case MTIME:
		  index = (view->date_filter.op == GT) ? MODIFIED_SINCE : MODIFIED_BEFORE;	//0 = 1st combo string
		  break;
		case ATIME:
		  index = (view->date_filter.op == GT) ? ACCESSED_SINCE : ACCESSED_BEFORE;
		  break;
		case CTIME:
		  index = (view->date_filter.op == GT) ? CHANGED_SINCE : CHANGED_BEFORE;
		  break;
		default:
		  index = MODIFIED_SINCE;
		  break;
	}
	gtk_combo_box_set_active (GTK_COMBO_BOX (rt->operation_combo), index) ;

	//get which date format to use
	rt->date_index = e2_option_int_get ("date-string");
	if (rt->date_index > 5)
		rt->date_index = 0;	//out of range, use default format (should never happen)

	utf = (view->date_filter.active) ?
		e2_date_filter_dialog_get_string (view->date_filter.time, rt->date_index):
		e2_utils_get_time_string (date_format[rt->date_index], view->date_filter.time);
	rt->date_entry = e2_widget_add_entry (hbox, utf, FALSE, FALSE);
	g_free (utf);
	gtk_widget_set_size_request (rt->date_entry, 120, 30);
#ifdef E2_ASSISTED
	GtkWidget *label = (GtkWidget *) g_object_get_data (G_OBJECT (rt->dialog),
		"e2-dialog-label");
	e2_widget_set_label_relations (label, rt->date_entry);
#endif
	//handle <Return> key-presses when the entry is focused
	g_signal_connect (G_OBJECT (rt->date_entry), "activate",
		G_CALLBACK (_e2_date_filter_dialog_activated_cb), rt);

	//cleanup if the dialog rt data becomes invalid
	g_signal_connect (
#ifdef USE_GTK3_0
	G_OBJECT (view->treeview),
#else
	GTK_OBJECT (view->treeview),
#endif
		"destroy", G_CALLBACK (_e2_date_filter_dialog_destroy_cb), rt);

	//now the buttons
	if (!gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM (item)))
		//user has just toggled off
		e2_dialog_add_defined_button (rt->dialog, &E2_BUTTON_REMOVE);
	e2_button_derive (&no_btn, &E2_BUTTON_NO, BTN_NO_CANCEL);

	e2_dialog_show (rt->dialog, app.main_window, 0,
		&no_btn, &E2_BUTTON_APPLY, NULL);
	NEEDOPENBGL
}
