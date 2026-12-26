/* $Id: e2p_rename.c 3084 2015-08-25 05:38:14Z tpgww $

Copyright (C) 2005-2017 tooar <tooar@emelfm2.net>

This file is part of emelFM2.
emelFM2 is free software; you can redistribute it and/or modify it under the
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
@file plugins/e2p_rename.c
@brief file-rename plugin

This file contains functions related to creation of a file-rename dialog,
and execution of a find & rename task in accord with options selected in
that dialog.
*/

/* TODO
FIXME's
hard = detect end of shell command, and update start/stop/help btn sensitivity accordingly
share code with the find plugin ?
*/

#include "emelfm2.h"
#include <string.h>
#include <dirent.h>
#include <fnmatch.h>
#include <regex.h>
#include "e2p_rename.h"
#include "e2_plugins.h"
#include "e2_dialog.h"
#include "e2_task.h"
#include "e2_icons.h"
#include "e2_filestore.h"
#include "e2_fs.h"

//signature component, must match 'core' of this file name and likewise for corresponding icon file name
#define ANAME "rename"

//number of counter-macros which are recognised in the replacement name pattern
#define MAX_COUNTERS 4

typedef struct _E2P_RenameData
{
	const gchar *wildcard;	//pattern with wildcards for matching names, localised, or
							//NULL if the regular expression is to be used
	regex_t compiled;		//for matching names if there's no wildcard pattern, and
							//for finding the groups, or parts matched by wildcards
	gboolean compiled_ok;	//TRUE if there is a regular expression
	gint groups;			//number of groups in the regular expression
	const gchar *newpattern;	//pattern for new names, localised, or NULL if only
							//the case is to be changed
	gboolean regex;			//TRUE if newpattern may refer to groups, instead of having wildcards
	guint count;			//number of names created already
	gboolean lower;
	gboolean upper;
	GPtrArray *candidates;	//array of absolute path strings, each member matches
							//pattern, localised encoding
	E2_RenDialogRuntime *rt;//dialog data, to make things available during treewalk
} E2P_RenameData;

static PluginIface iface;

static gboolean flags[MAX_RENFLAGS];	//session-cache for toggle-values, used for new dialogs
static GList *dir_history;
static GList *pattern_history;
static GList *newpattern_history;

static gboolean _e2p_renameQ (E2_ActionTaskData *qed);

  /*********************/
 /***** utilities *****/
/*********************/

/**
@brief set specified flag to T/F, for the dialog and for new ones


@param f enumerated value of flag to be set
@param value new value for the flag
@param rt ptr to dialog data struct

@return
*/
static void _e2p_ren_set_flag (renflag_t f, gboolean value, E2_RenDialogRuntime *rt)
{
	if (f < MAX_RENFLAGS)
	{
		flags [(gint) f] = rt->flags [(gint) f] = value;
		printd (DEBUG, "Set rename-flag %d, now %s", f, value ? "TRUE":"FALSE");
	}
}
/**
@brief return the value of a specified flag

@param f enumerated value of flag to be interrogated
@param rt ptr to dialog data struct

@return flag value, T/F, or FALSE if the value is not recognised
*/
static gboolean _e2p_ren_get_flag (renflag_t f, E2_RenDialogRuntime *rt)
{
	if (f < MAX_RENFLAGS)
		return (rt->flags [(gint) f]);
	else
		return FALSE;
}
/**
@brief cleanup flags related to radio-buttons group

Ensure one and only one flag in @a checks is set

@param checks array of flag enums
@param count no. of items in @a checks
@param def enumerated value of flag to become default, if all flags in @a checks are FALSE

@return flag value, T/F, or FALSE if the value is not recognised
*/
static void _e2p_ren_clean_flags (renflag_t checks[], guint count, renflag_t def)
{
	gboolean set = FALSE;
	guint i;
	for (i = 0; i < count; i++)
	{
		renflag_t f = checks[i];
		if (flags[f])
		{
			if (!set)
				set = TRUE;
			else
				flags[f] = FALSE;
		}
	}
	if (!set)
		flags[def] = TRUE;
}
/* *
@brief set most flags to FALSE

@return
*/
/*UNUSED
static void _e2p_ren_reset_flags (void)
{
	gint i;
	for (i = 0; i < MAX_RENFLAGS; i++)
		flags[i] = FALSE;
	flags[SEARCH_CURRENT_P] = TRUE;
	flags[OLD_WILD_P] = TRUE;
	flags[NEW_THIS_P] = TRUE;
	flags[CONFIRM_P] = TRUE;
} */
/**
@brief convert a wildcard pattern to an extended regular expression
There's a group for each '*' and '?', which are greedy. Characters with a special
meaning in regular expressions only are escaped.

@param pattern string to be processed

@return newly-allocated regular expression for the whole of a name
*/
static gchar *_e2p_ren_wild2regex (const gchar *pattern)
{
	const gchar *s, *end;
	GString *regex = g_string_new ("^");
	for (s = pattern; *s != '\0'; s++)
	{
		if (*s == '*')
			g_string_append (regex, "(.*)");
		else if (*s == '?')
			g_string_append (regex, "(.)");
		else if (*s == '[')
		{
			//find the end of the list, a ']' at its start or in a class doesn't count
			gboolean negated = (s[1] == '!' || s[1] == '^');
			const gchar *list = (negated) ? s + 2 : s + 1;
			for (end = (*list == ']') ? list + 1 : list; *end != '\0' && *end != ']'; end++)
			{
				if (*end == '[' && end[1] != '\0' && strchr (":.=", end[1]) != NULL)
				{
					const gchar close[] = { end[1], ']', '\0' };
					const gchar *next = strstr (end + 2, close);
					if (next != NULL)
						end = next + 1;
				}
			}
			if (*end == '\0')	//an ordinary character
				g_string_append (regex, "\\[");
			else
			{
				g_string_append (regex, (negated) ? "[^" : "[");
				g_string_append_len (regex, list, end - list + 1);
				s = end;
			}
		}
		else
		{
			if (*s == '\\' && s[1] != '\0')
				s++;
			if (strchr ("\\.^$+(){}|*?[", *s) != NULL)
				g_string_append_c (regex, '\\');
			g_string_append_c (regex, *s);
		}
	}
	g_string_append_c (regex, '$');
	return g_string_free (regex, FALSE);
}
/**
@brief get the number of a group from the replacement pattern

@param s pointer to the text after a '\', it's moved behind the number
@param groups the number of groups

@return the number, 0 for the whole name, or -1 if there's no such group
*/
static gint _e2p_ren_parse_backref (const gchar **s, gint groups)
{
	gint group;
	const gchar *c = *s;
	if (*c == 'g')	//g{N} or g{-N}, where -1 is the last one
	{
		gchar *end;
		glong number = strtol (c + 2, &end, 10);
		if (end == c + 2)
			return -1;
		while (*end == ' ')
			end++;
		if (*end != '}')
			return -1;
		*s = end + 1;
		if (number < 0)
		{
			number += groups + 1;
			return (number > 0) ? (gint)number : -1;
		}
		return (number <= groups) ? (gint)number : -1;
	}
	group = *c++ - '0';
	//more digits are ordinary text if there aren't so many groups
	while (group > 0 && g_ascii_isdigit (*c) && group * 10 + *c - '0' <= groups)
		group = group * 10 + *c++ - '0';
	*s = c;
	return (group <= groups) ? group : -1;
}
/**
@brief create a name from the replacement pattern

These are replaced:
 \0 by the whole of the current name
 \1, \g{1}, \g{-1} etc by groups of the regular expression
 * and ? by what the wildcards of the current-name pattern stand for, in their order
 %c[start][,width] by a number, but only MAX_COUNTERS times
A '\' before one of these characters, or in general if regular expressions are
used, makes the next one an ordinary character.

@param data pointer to rename data struct
@param name the current name, localised
@param matches the positions of the whole name and all groups in @a name

@return newly-allocated name, localised, or NULL if a back-reference isn't valid
*/
static gchar *_e2p_ren_expand (E2P_RenameData *data, const gchar *name,
	const regmatch_t *matches)
{
	const gchar *s = data->newpattern;
	gint wildcards = 0, counters = 0;
	GString *result = g_string_sized_new (NAME_MAX);
	while (*s != '\0')
	{
		gint group;
		if (*s == '\\' && (s[1] == '0' || (data->regex
			&& (g_ascii_isdigit (s[1]) || (s[1] == 'g' && s[2] == '{')))))
		{
			s++;
			group = _e2p_ren_parse_backref (&s, data->groups);
			if (group < 0)
			{
				g_string_free (result, TRUE);
				return NULL;
			}
		}
		else if (*s == '\\' && s[1] != '\0'
			&& (data->regex || strchr ("\\*?%", s[1]) != NULL))
		{
			g_string_append_c (result, s[1]);
			s += 2;
			continue;
		}
		else if ((*s == '*' || *s == '?') && !data->regex)
		{
			s++;
			group = ++wildcards;
			if (group > data->groups)
				continue;	//there's nothing for it
		}
		else if (*s == '%' && s[1] == 'c' && counters < MAX_COUNTERS)
		{
			gulong start = 1, width = 1;
			s += 2;
			if (g_ascii_isdigit (*s))
				start = strtoul (s, (gchar **)&s, 10);
			if (*s == ',' && g_ascii_isdigit (s[1]))
				width = strtoul (s + 1, (gchar **)&s, 10);
			g_string_append_printf (result, "%0*lu", (gint) MIN (width, NAME_MAX),
				start + data->count);
			counters++;
			continue;
		}
		else
		{
			g_string_append_c (result, *s++);
			continue;
		}
		if (matches[group].rm_so >= 0)	//this group was used
			g_string_append_len (result, name + matches[group].rm_so,
				matches[group].rm_eo - matches[group].rm_so);
	}
	return g_string_free (result, FALSE);
}
/**
@brief determine replacement name for an item

@param data pointer to rename data struct
@param name current name of the item, localised

@return replacement name, newly-allocated localised string, or NULL if it can't be determined
*/
static gchar *_e2p_ren_get_new_name (E2P_RenameData *data, const gchar *name)
{
	gchar *newname;
	if (data->newpattern != NULL)
	{
		regmatch_t matches[data->groups + 1];
		if (data->compiled_ok)
		{
			//names which aren't valid in the current encoding may not match
			if (regexec (&data->compiled, name, data->groups + 1, matches, 0) != 0)
				return NULL;
		}
		matches[0].rm_so = 0;
		matches[0].rm_eo = strlen (name);
		newname = _e2p_ren_expand (data, name, matches);
		data->count++;
	}
	else
		newname = g_strdup (name);

	if (newname != NULL && (data->lower || data->upper))
	{
		gchar *changed, *utf = F_FILENAME_FROM_LOCALE (newname);
		if (g_utf8_validate (utf, -1, NULL))
		{
			gchar *cased = (data->lower) ? g_utf8_strdown (utf, -1) : g_utf8_strup (utf, -1);
			changed = D_FILENAME_TO_LOCALE (cased);
			g_free (cased);
		}
		else
			changed = (data->lower) ? g_ascii_strdown (newname, -1) : g_ascii_strup (newname, -1);
		F_FREE (utf, newname);
		g_free (newname);
		newname = changed;
	}
	return newname;
}
/**
@brief check whether @a name is a candidate for renaming

@param name localised name string of candidate
@param data pointer to rename data struct

@return TRUE if @a name matches the pattern sought
*/
static gboolean _e2p_ren_match_name (const gchar *name, E2P_RenameData *data)
{
	return (data->wildcard != NULL) ?
		!fnmatch (data->wildcard, name, 0):
		!regexec (&data->compiled, name, 0, NULL, 0);
}
/**
@brief when recursing, update matching items array
This is a callback for a treewalk function.
Absolute paths of matched item(s) are stored in an array
Expects BGL to be open
@param localpath absolute path of item reported by the walker, localised string
@param statptr pointer to struct stat with data about @a localpath
@param status code from the walker, indicating what type of report it is
@param twdata pointer to tw data struct

@return E2TW_CONTINUE, or E2TW_STOP after the user has stopped the search
*/
static E2_TwResult _e2p_ren_twcb (VPATH *localpath,
	const struct stat *statptr, E2_TwStatus status, E2P_RenameData *twdata)
{
	if (g_atomic_int_get (&twdata->rt->abort))
		return E2TW_STOP;
	gchar *s;
	switch (status)
	{
		case E2TW_DM:	//directory, not opened due to different file system (reported upstream)
		case E2TW_DL:	//directory, not opened due to tree-depth limit (reported upstream)
		case E2TW_DNR:	//unreadable directory (for which, error is reported upstream)
		case E2TW_DP:	//directory, finished, so its content is renamed before
		case E2TW_F:	//not directory or link
		case E2TW_SL:	//symbolic link
		case E2TW_SLN:	//symbolic link naming non-existing file
			//the first call here provides the root dir for the search
			//distinguished by a trailing /
			s = strrchr (VPSTR (localpath), G_DIR_SEPARATOR);
			//really, there must be a / in the string, but test anyway ...
			s = (s == NULL) ? (gchar *)localpath : s+1;
			//s now at the name start, or after a trailing / from the root dir
			if ((ITEM_ISHIDDEN(s) && (s[1] == '\0' || (s[1] == '.' && s[2] == '\0')))
				|| *s == '\0'	//this is the first call, with just the root dir
			)
				break;
			if (_e2p_ren_match_name (s, twdata))
				g_ptr_array_add (twdata->candidates, g_strdup(VPSTR(localpath)));
			break;
//		case E2TW_D:	//directory, before its content
//		case E2TW_DRR:	//directory now readable
//		case E2TW_NS:	//un-stattable item (for which, error is reported upstream)
		default:
			break;
	}
	return E2TW_CONTINUE;
}
/* *
@brief when not recursing, update matching items array

@param dirpath localised path of directory to scan for matching items
@param data pointer to rename data struct
@return
*/
/*static void _e2p_ren_dirscan (gchar *dirpath, E2P_RenameData *data)
{
	gchar *msg, *joined;
	struct dirent *entry;
	struct dirent entrybuf;
#ifdef E2_VFSTMP
	//this open/iterate/clode mechanism probably useless for vfs dir
#endif
	DIR *dp = e2_fs_dir_open (dirpath E2_ERR_NONE());
	if (dp == NULL)
	{
		gchar *utf = F_DISPLAYNAME_FROM_LOCALE (dirpath);
		msg = g_strdup_printf (_("Cannot open directory %s"), utf);
		F_FREE (utf, dirpath);
		e2_output_print_error (msg, TRUE);
		return;
	}

	while (!e2_fs_dir_read (dp, &entrybuf, &entry E2_ERR_NONE()) && entry != NULL)	//FIXME vfs
	{
		if (ITEM_ISHIDDEN(entry->d_name)
			&& (entry->d_name[1] == '\0' || !strcmp (entry->d_name, ".."))
			)
			continue;
		if (_e2p_ren_match_name (entry->d_name, data))
		{
			joined = e2_utils_strcat (dirpath, entry->d_name);
			g_ptr_array_add (data->candidates, joined);
		}
	}

	e2_fs_dir_close (dp E2_ERR_NONE());
}
*/
/**
@brief get the text of a combobox's entry
Expects BGL closed
@param combo the combobox

@return newly-allocated copy of the text, UTF-8
*/
static gchar *_e2p_ren_get_text (GtkWidget *combo)
{
	return g_strdup (gtk_entry_get_text (
#ifdef USE_GTK2_14
		GTK_ENTRY (gtk_bin_get_child (GTK_BIN (combo)))
#else
		GTK_ENTRY (GTK_BIN (combo)->child)
#endif
		));
}
/**
@brief start or finish working, and update the dialog accordingly
Expects BGL closed
@param rt ptr to dialog data struct
@param working TRUE to start

@return
*/
static void _e2p_ren_set_working (E2_RenDialogRuntime *rt, gboolean working)
{
	rt->working = working;
	*rt->status = (working) ? E2_TASK_RUNNING : E2_TASK_PAUSED;
	if (rt->closed)
		return;
	gtk_widget_set_sensitive (rt->help_button, !working);
	gtk_widget_set_sensitive (rt->start_button, !working);
	gtk_widget_set_sensitive (rt->stop_button, working);
	e2_dialog_set_cursor (rt->dialog, (working) ? GDK_WATCH : GDK_LEFT_PTR);
}
/**
@brief check whether the items in a directory are shown by a file-list
@param view data for the file-list
@param dir path of the directory, UTF-8 string with or without a trailing separator

@return TRUE if they're shown
*/
static gboolean _e2p_ren_is_shown (ViewInfo *view, const gchar *dir)
{
	gsize len = strlen (dir);
	if (len > 0 && dir[len-1] == G_DIR_SEPARATOR)
		len--;
	return (!strncmp (view->dir, dir, len) && !strcmp (view->dir + len, G_DIR_SEPARATOR_S));
}
/**
@brief check whether an item can have a certain name
Items can also be moved by a name which has a path
@param name localised name or NULL

@return TRUE if the name is possible
*/
static gboolean _e2p_ren_is_valid (const gchar *name)
{
	const gchar *last;
	if (name == NULL)
		return FALSE;
	last = strrchr (name, G_DIR_SEPARATOR);
	last = (last != NULL) ? last + 1 : name;
	return (*last != '\0' && strcmp (last, ".") && strcmp (last, ".."));
}
/**
@brief check whether an item would be replaced by renaming another one
If the filesystem ignores the case of names, an item exists also with other names
@param oldpath path of the item to be renamed
@param newpath its new path, which may exist already

@return TRUE if @a newpath is another item
*/
static gboolean _e2p_ren_is_other_item (VPATH *oldpath, VPATH *newpath)
{
	struct stat oldsb, newsb;
	if (e2_fs_lstat (newpath, &newsb E2_ERR_NONE()))
		return FALSE;
	if (e2_fs_lstat (oldpath, &oldsb E2_ERR_NONE())
		|| oldsb.st_ino != newsb.st_ino || oldsb.st_dev != newsb.st_dev)
		return TRUE;
	//the same item, but it may have two names (hard links)
	return e2_fs_path_is_cased (newpath);
}
/**
@brief perform rename task
This is called by the task's thread, BGL closed. The dialog can be used, and even
closed, whenever BGL is opened here. Then rt->abort is set.

@param rt ptr to dialog data struct

@return
*/
static void _e2p_ren_rename (E2_RenDialogRuntime *rt)
{
	//these are copies, the dialog may be used while this is working
	gchar *old = NULL, *new = NULL;
	gboolean confirm = _e2p_ren_get_flag (CONFIRM_P, rt);
	gboolean recurse = _e2p_ren_get_flag (SEARCH_SUBDIRS_P, rt);
	gboolean selected = _e2p_ren_get_flag (OLD_SEL_P, rt);
	gboolean wild = _e2p_ren_get_flag (OLD_WILD_P, rt);
	if (!selected)
	{
		old = _e2p_ren_get_text (rt->pattern);
		if (*old == '\0')
		{
			e2_output_print_error (_("No current name pattern is specified"), FALSE);
			g_free (old);
			return;
		}
		e2_list_update_history (&pattern_history, old, NULL, 20, FALSE);
	}

	if (_e2p_ren_get_flag (NEW_THIS_P, rt))
	{
		const gchar *msg = NULL;
		new = _e2p_ren_get_text (rt->newpattern);
		if (*new == '\0')
			msg = _("No replacement name pattern is specified");
		//eliminate inappropriate replacement pattern entered when processing selected items
		//(but no check for regex backrefs, \0 is ok)
		else if (selected && strpbrk (new, "?*") != NULL)	//always ascii
			msg = _("Replacement name pattern cannot have wildcard(s)");
		if (msg != NULL)
		{
			e2_output_print_error ((gchar *)msg, FALSE);
			g_free (old);
			g_free (new);
			return;
		}
		e2_list_update_history (&newpattern_history, new, NULL, 20, FALSE);
	}

	_e2p_ren_set_working (rt, TRUE);

	gchar *tmp;
	gchar *oldlocal = NULL, *newlocal = NULL;	//localised patterns
	gchar *startdir = NULL;	//localised
	gboolean multi;
	GtkWidget *dialog = NULL;
	DialogButtons choice;
	gpointer *p;
	guint indx;
	E2P_RenameData data;
#ifdef E2_VFS
	VPATH sdata;
#endif

	//get paths/names of items to replace
	gboolean result;
	memset (&data, 0, sizeof (E2P_RenameData));
	data.rt = rt;
	data.candidates = g_ptr_array_new ();
	data.lower = _e2p_ren_get_flag (NEW_LOWER_P, rt);
	data.upper = _e2p_ren_get_flag (NEW_UPPER_P, rt);
	if (new != NULL)
		data.newpattern = newlocal = D_FILENAME_TO_LOCALE (new);

	if (selected)
	{
		gboolean other = _e2p_ren_get_flag (SEARCH_OTHER_P, rt);
		ViewInfo *view = (other) ? other_view : curr_view;
		E2_ListChoice pane = (other) ? PANEINACTIVE : PANEACTIVE;
#ifdef E2_VFS
		sdata.spacedata = view->spacedata;
#endif
		//get the selected items directly, parsing a quoted macro-expansion
		//fails for names which contain quotes or backslashes
		e2_filestore_disable_one_refresh (pane);
		GList *member, *sel = e2_fileview_get_selected_local (view, FALSE);
		if (sel != NULL)
		{
			gchar *localdir = D_FILENAME_TO_LOCALE (view->dir);
			for (member = sel; member != NULL; member = member->next)
			{
				gchar *local = e2_utils_strcat (localdir,
					((FileInfo *)member->data)->filename);
				if (local != NULL)
					g_ptr_array_add (data.candidates, local);
			}
			g_free (localdir);
			g_list_free (sel);
		}
		else
			e2_output_print_error ((other) ?
				_("No item selected in other pane") : _("No item selected"), FALSE);
		e2_filestore_enable_one_refresh (pane);
		result = (data.candidates->len > 0);
	}
	else	//not renaming selected items
	{
		result = TRUE;
		//get search-start dir, with a trailing /, among other reasons
		//to signal to the tw cb which is the search-root to be ignored
		if (_e2p_ren_get_flag (SEARCH_CURRENT_P, rt))
		{
#ifdef E2_VFS
			sdata.spacedata = curr_view->spacedata;
#endif
			startdir = D_FILENAME_TO_LOCALE (curr_view->dir);
		}
		else if (_e2p_ren_get_flag (SEARCH_OTHER_P, rt))
		{
#ifdef E2_VFS
			sdata.spacedata = other_view->spacedata;
#endif
			startdir = D_FILENAME_TO_LOCALE (other_view->dir);
		}
		else if (_e2p_ren_get_flag (SEARCH_ALL_P, rt))
		{
#ifdef E2_VFS
			sdata.spacedata = curr_view->spacedata;
#endif
			startdir = g_strdup (G_DIR_SEPARATOR_S);	//root of filesystem tree FIXME vfs
			recurse = TRUE;
		}
		else	//search in specified dir
		{
#ifdef E2_VFS
# ifdef E2_VFSTMP
	FIXME get relevant space
# endif
			sdata.spacedata = curr_view->spacedata;
#endif
			gchar *entered = _e2p_ren_get_text (rt->directory);
			gchar *dir = e2_utils_pass_whitespace (entered);
			if (dir == NULL)
				result = FALSE;
			else
			{
				if (*dir != G_DIR_SEPARATOR)
				{
					tmp = e2_utils_strcat (curr_view->dir, dir);
					g_free (entered);
					dir = entered = tmp;
					gtk_entry_set_text (
#ifdef USE_GTK2_14
						GTK_ENTRY (gtk_bin_get_child (GTK_BIN (rt->directory))),
#else
						GTK_ENTRY (GTK_BIN (rt->directory)->child),
#endif
						dir);
				}
				e2_list_update_history (&dir_history, dir, NULL, 20, FALSE);
				startdir = D_FILENAME_TO_LOCALE (dir);
			}
			g_free (entered);
		}

		if (result)
		{
			if (wild)	//exact or wildcard match
			{
				data.wildcard = oldlocal = D_FILENAME_TO_LOCALE (old);
				tmp = _e2p_ren_wild2regex (oldlocal);
			}
			else //regex match
				tmp = D_FILENAME_TO_LOCALE (old);
			data.compiled_ok = !regcomp (&data.compiled, tmp, REG_EXTENDED);
			g_free (tmp);
			if (data.compiled_ok)
				data.groups = (gint)data.compiled.re_nsub;
			else
			{
				result = FALSE;
				tmp = g_strdup_printf (_("Error in regular expression %s"), old);
				e2_output_print_error (tmp, TRUE);
			}
			data.regex = !wild;

			if (result)
			{
				//accumulate array of matching items, path-by-path
				//add trailing / if need be
				if (!g_str_has_suffix (startdir, G_DIR_SEPARATOR_S))
				{
					tmp = startdir;
					startdir = e2_utils_strcat (tmp, G_DIR_SEPARATOR_S);
					g_free (tmp);
				}
#ifdef E2_VFS
				sdata.path = startdir;
#endif
				OPENBGL
				result = e2_fs_tw (
#ifdef E2_VFS
					&sdata,
#else
					startdir,
#endif
					_e2p_ren_twcb, &data, (recurse) ? -1 : 1,
					((recurse) ? E2TW_PHYS : E2TW_QT | E2TW_PHYS) E2_ERR_NONE());
				CLOSEBGL

				if (g_atomic_int_get (&rt->abort))
					result = FALSE;
				else if (result && data.candidates->len == 0)
				{
					//couldn't find anything
					tmp = g_strdup_printf (_("Cannot find anything which matches %s"), old);
					e2_output_print_error (tmp, TRUE);
					result = FALSE;
				}
			}
		}
	}

	if (result && data.newpattern != NULL)
	{
		//check the references to groups, with a name where none is used
		regmatch_t matches[data.groups + 1];
		memset (matches, -1, sizeof (matches));
		tmp = _e2p_ren_expand (&data, "", matches);
		if (tmp == NULL)
		{
			e2_output_print_error (
				_("Replacement name pattern refers to a group which doesn't exist"), FALSE);
			result = FALSE;
		}
		g_free (tmp);
	}

	if (!result)
		goto cleanup;

	multi = (data.candidates->len > 1);

	if (confirm)
	{ //setup for repeated non-modal dialogs
		dialog = e2_dialog_create (_("confirm"), STOCK_NAME_DIALOG_QUESTION, DUMMY_RESPONSE_CB, NULL,
			"%s", "");	//the label is filled for each item
		//set default button to 'no'
		if (multi)
		{
			e2_dialog_set_negative_response (dialog, E2_RESPONSE_NOTOALL);
			e2_dialog_add_defined_button (dialog, &E2_BUTTON_CANCEL);
		}
		else
			e2_dialog_set_negative_response (dialog, GTK_RESPONSE_NO);

		E2_Button local_btn;
		//set no label
		e2_button_derive (&local_btn, &E2_BUTTON_NO,
				(multi) ? BTN_NO_SKIP : BTN_NO_CANCEL);

		local_btn.showflags |= E2_BTN_DEFAULT;
		e2_dialog_add_defined_button (dialog, &local_btn);

		local_btn = E2_BUTTON_YES;
		local_btn.label = _("_Rename");
		local_btn.name = STOCK_NAME_CONVERT;
		local_btn.showflags &= ~E2_BTN_DEFAULT;
		e2_dialog_add_defined_button (dialog, &local_btn);

		e2_dialog_setup (dialog, app.main_window);
	}

	e2_filestore_disable_refresh ();
	rt->norefresh = TRUE;

	//walk the array of matching filepaths
	for (p = data.candidates->pdata, indx = 0;
		indx < data.candidates->len && !g_atomic_int_get (&rt->abort);
		p++, indx++)
	{
		gchar *localpath = *((gchar **)p); //localised
		gchar *localbase = g_path_get_basename (localpath); //localised
		gchar *localdir = g_path_get_dirname (localpath); //localised

		gchar *utfbase = F_FILENAME_FROM_LOCALE (localbase);
		gchar *utfdir = F_FILENAME_FROM_LOCALE (localdir);

		//check for filelist refresh needed
		gboolean incurr = _e2p_ren_is_shown (curr_view, utfdir);
		gboolean inothr = _e2p_ren_is_shown (other_view, utfdir);
		//get the replacement basename
		gchar *newbase = _e2p_ren_get_new_name (&data, localbase);
		if (!_e2p_ren_is_valid (newbase) || !strcmp (newbase, localbase))
		{
			if (!_e2p_ren_is_valid (newbase))
			{
				tmp = g_strdup_printf (_("Cannot rename %s"), utfbase);
				e2_output_print_error (tmp, TRUE);
			}
			g_free (newbase);
			F_FREE (utfbase, localbase);
			g_free (localbase);
			F_FREE (utfdir, localdir);
			g_free (localdir);
			continue;
		}
		gchar *utfnew = F_FILENAME_FROM_LOCALE (newbase);
		gchar *newpath = g_build_filename (localdir, newbase, NULL);

#ifdef E2_VFS
		VPATH sdata = { localpath, sdata.spacedata};
		VPATH ddata = { newpath, sdata.spacedata };
#endif
		//check for overwrite
		gboolean exists = _e2p_ren_is_other_item (
#ifdef E2_VFS
			&sdata, &ddata);
#else
			localpath, newpath);
#endif

		if (confirm)
		{
			const gchar *fmt = (exists) ?
				_("Rename\n<b>%s</b>\nto\n<b>%s</b> (which already exists)\nin %s"):
				_("Rename\n<b>%s</b>\nto\n<b>%s</b>\nin %s");
			gchar *prompt = g_markup_printf_escaped (fmt, utfbase, utfnew, utfdir);
			GtkWidget *label = g_object_get_data (G_OBJECT (dialog), "e2-dialog-label");
			gtk_label_set_markup (GTK_LABEL (label), prompt);
			g_free (prompt);

			gtk_widget_show_all (dialog);

			*rt->status = E2_TASK_PAUSED;
			rt->question = dialog;
			choice = e2_dialog_wait (dialog, TRUE, TRUE, multi, TRUE);
			rt->question = NULL;
			*rt->status = E2_TASK_RUNNING;
			gtk_widget_hide (dialog);
		}
		else	//no individual name-confirmation
		{
			if (exists)
			{
				OPENBGL
				choice = e2_dialog_ow_check (
#ifdef E2_VFS
					&sdata, &ddata,
#else
					localpath, newpath,
#endif
					NOALL);
				CLOSEBGL
			}
			else
				choice = OK;
		}
		if (choice == OK)
		{
			gboolean success;

			OPENBGL	//downstream errors invoke local mutex locking
#ifdef E2_VFS
			success = e2_task_backend_rename (&sdata, &ddata);
#else
			success = e2_task_backend_rename (localpath, newpath);
#endif
			if (success)
			{
				//show renamed item in filelist(s), if needed (with open bgl)
				if (incurr)
					e2_fileview_adjust_name (curr_view,
						localbase, newbase, utfbase, utfnew, exists);
				if (inothr)
					e2_fileview_adjust_name (other_view,
						localbase, newbase, utfbase, utfnew, exists);
				CLOSEBGL
				if (!confirm)
				{	//we didn't ask already, so show what's done
					gchar *msg = g_strdup_printf (_("Renamed %s to %s in %s"),
						utfbase, utfnew, utfdir);
					e2_output_print (&app.tab, msg, NULL, TRUE, NULL);
					g_free (msg);
				}
			}
			else
			{
				CLOSEBGL
			}
		}

		F_FREE (utfbase, localbase);
		g_free (localbase);
		F_FREE (utfdir, localdir);
		g_free (localdir);
		F_FREE (utfnew, newbase);
		g_free (newbase);
		g_free (newpath);

		if (choice == NO_TO_ALL)
			//confirm dialog or o/w dialog
			break;
	}	//end of candidate-paths loop

	if (dialog != NULL)
		gtk_widget_destroy (dialog);

	rt->norefresh = FALSE;
	e2_filestore_enable_refresh ();

cleanup:
	g_ptr_array_foreach (data.candidates, (GFunc)g_free, NULL);
	g_ptr_array_free (data.candidates, TRUE);
	if (data.compiled_ok)
		regfree (&data.compiled);
	g_free (old);
	g_free (new);
	g_free (startdir);
	g_free (oldlocal);
	g_free (newlocal);
	_e2p_ren_set_working (rt, FALSE);
}

  /*********************/
 /***** callbacks *****/
/*********************/

#ifdef E2_RENCHOOSER
/**
@brief change search directory

@param chooser the selection object
@param rt pointer to dialog data

@return
*/
static void _e2p_ren_choose_directory_cb (GtkFileChooser *chooser, E2_RenDialogRuntime *rt)
{
	NEEDCLOSEBGL
	gchar *uri = gtk_file_chooser_get_uri (chooser);
	if (uri != NULL)
	{
		gchar *dirpath = g_filename_from_uri (uri, NULL, NULL);
		if (dirpath != NULL)
		{
			if (*dirpath != '\0')
			{
				gchar *opendir = F_FILENAME_FROM_LOCALE (dirpath);
				gtk_entry_set_text (
#ifdef USE_GTK2_14
					GTK_ENTRY (gtk_bin_get_child (GTK_BIN (rt->directory))),
#else
					GTK_ENTRY (GTK_BIN (rt->directory)->child),
#endif
					opendir);
				F_FREE (opendir, dirpath);
			}
			g_free (dirpath);
		}
		g_free (uri);
	}
	NEEDOPENBGL
}
/**
@brief idle callback to add file-chooser button to dialog
This allows adding button in main-thread, which is needed to avoid crash
@param dialog the rename dialog, with a reference for this callback. If it has
 been closed already, it doesn't have any runtime data
@return FALSE to cancel idle
*/
static gboolean _e2p_ren_add_chooser (GtkWidget *dialog)
{
	CLOSEBGL
	E2_RenDialogRuntime *rt = g_object_get_data (G_OBJECT (dialog), "e2-runtime");
	if (rt != NULL)
	{
		const gchar *message = _("Choose directory");
		rt->chooser_button =
		gtk_file_chooser_button_new (message, GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER);
		gtk_file_chooser_set_show_hidden (GTK_FILE_CHOOSER (rt->chooser_button), TRUE);
		gtk_file_chooser_set_current_folder (GTK_FILE_CHOOSER (rt->chooser_button), rt->chooser_startdir);
		e2_widget_set_safetip (rt->chooser_button, message);
		g_signal_connect (G_OBJECT (rt->chooser_button), "current-folder-changed",
			G_CALLBACK (_e2p_ren_choose_directory_cb), rt);

		gtk_box_pack_end (GTK_BOX (rt->chooser_box), rt->chooser_button, FALSE, FALSE, 0);
		gboolean state = _e2p_ren_get_flag (SEARCH_THIS_P, rt);
		gtk_widget_set_sensitive (rt->chooser_button, state);
		gtk_widget_show (rt->chooser_button);
	}
	g_object_unref (G_OBJECT (dialog));
	OPENBGL
	return FALSE;
}
#endif
/**
@brief toggle specified option flag

@param button toggled button widget
@param flagnum pointerized number of the flag to be toggled

@return
*/
static void _e2p_ren_toggle_cb (GtkToggleButton *button, gpointer flagnum)
{
	E2_RenDialogRuntime *rt = g_object_get_data (G_OBJECT (button), "e2-runtime");
	NEEDCLOSEBGL
	//if this if this is during setup, before a widget is created ...
#ifdef USE_GTK2_20
	if (!gtk_widget_get_mapped (rt->dialog))
#else
	if (!GTK_WIDGET_MAPPED (rt->dialog))
#endif
	{
		NEEDOPENBGL
		return;
	}

	renflag_t flg = (renflag_t) flagnum;
	gboolean newflag =
#ifdef USE_GTK2_14
		gtk_toggle_button_get_active (button);
#else
		button->active;
#endif
	_e2p_ren_set_flag (flg, newflag, rt);
	switch (flg)
	{
		case OLD_SEL_P:
		  if (newflag
			&& (_e2p_ren_get_flag (SEARCH_ALL_P, rt)
			 || _e2p_ren_get_flag (SEARCH_THIS_P, rt)))
			  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (rt->active_button), TRUE);
		  if (newflag)
		  {
			gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (rt->recurse_button), FALSE);
			gtk_widget_set_sensitive (rt->pattern, FALSE);
		  }
		  gtk_widget_set_sensitive (rt->recurse_button, !newflag);
		  break;
		case OLD_WILD_P:
		case OLD_REGEX_P:
		  if (newflag)
		  {
			gtk_widget_set_sensitive (rt->pattern, TRUE);
			gtk_widget_grab_focus (
#ifdef USE_GTK2_14
				gtk_bin_get_child (GTK_BIN (rt->pattern))
#else
				GTK_BIN (rt->pattern)->child
#endif
			);
		  }
		  break;
		case SEARCH_ALL_P:
		  if (newflag)
		  {
			if (_e2p_ren_get_flag (OLD_SEL_P, rt))
			  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (rt->wild_button), TRUE);
		  }
		  break;
		case SEARCH_THIS_P:
		  gtk_widget_set_sensitive (rt->directory, newflag);
#ifdef E2_RENCHOOSER
		  if (rt->chooser_button != NULL)	//it's created a bit later than the others
			gtk_widget_set_sensitive (rt->chooser_button, newflag);
#endif
		  if (newflag)
		  {
			if (_e2p_ren_get_flag (OLD_SEL_P, rt))
			  gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (rt->wild_button), TRUE);
			gtk_widget_grab_focus (
#ifdef USE_GTK2_14
				gtk_bin_get_child (GTK_BIN (rt->directory))
#else
				GTK_BIN (rt->directory)->child
#endif
			);
		  }
		  break;
		case NEW_THIS_P:
		  gtk_widget_set_sensitive (rt->newpattern, newflag);
		  if (newflag)
			gtk_widget_grab_focus (
#ifdef USE_GTK2_14
				gtk_bin_get_child (GTK_BIN (rt->newpattern))
#else
				GTK_BIN (rt->newpattern)->child
#endif
		  );
		  break;
		default:
		  break;
	}
	NEEDOPENBGL
}
/**
@brief toggle specified option flag

@param button toggled button widget
@param flagnum pointerized number of the flag to be toggled

@return
*/
static void _e2p_ren_grouptoggle_cb (GtkToggleButton *button, gpointer flagnum)
{
	renflag_t flg = (renflag_t) flagnum;
	E2_RenDialogRuntime *rt = g_object_get_data (G_OBJECT (button), "e2-runtime");
	gboolean newflag =
#ifdef USE_GTK2_14
		gtk_toggle_button_get_active (button);
#else
		button->active;
#endif
	_e2p_ren_set_flag (flg, newflag, rt);
	if (newflag)
	{	//clear all other members of the group
		GtkToggleButton *tmp = (GtkToggleButton *)g_object_get_data
			(G_OBJECT (button), "group_leader");
		GSList *members;
		NEEDCLOSEBGL
		for (members = g_object_get_data (G_OBJECT (tmp), "group_members");
			 members != NULL; members = members->next)
		{
			tmp = (GtkToggleButton *)members->data;
			if (tmp != button)
				gtk_toggle_button_set_active (tmp, FALSE);
		}
		NEEDOPENBGL
	}
}
/**
@brief adjust directory string in @a entry
After a keypress, this clears any selection and completes the path.
If the current content is not an absolute path, the active-pane directory
is referenced for completion.
@param entry the entry widget for directory data
@param event pointer to event data struct
@param data UNUSED data specified when callback was connnected

@return TRUE if the key was non-modified and a textkey and completion was done
*/
static gboolean _e2p_ren_key_press2_cb (GtkWidget *entry, GdkEventKey *event,
	gpointer data)
{
	if ((event->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK
		| GDK_MOD3_MASK | GDK_MOD4_MASK | GDK_MOD5_MASK	//CHECKME
#ifdef USE_GTK2_10
		| GDK_SUPER_MASK | GDK_HYPER_MASK | GDK_META_MASK
#endif
	)) == 0
		&& (event->keyval < 0xF000 || event->keyval > 0xFFFF))
	{
		NEEDCLOSEBGL
		gboolean ret = e2_fs_complete_dir (entry, event->keyval, 0); //default is active pane
		NEEDOPENBGL
		return ret;
	}
	return FALSE;
}
/**
@brief entry-activation signal callback to commence renaming

@param entry UNUSED entry widget which was activated
@param rt ptr to dialog data struct

@return
*/
static void _e2p_ren_activation_cb (GtkEntry *entry, E2_RenDialogRuntime *rt)
{
	gtk_dialog_response (GTK_DIALOG (rt->dialog), E2_RESPONSE_USER1);
}
/**
@brief stop searching or renaming, if that's going on
Expects BGL closed
@param rt ptr to dialog data struct

@return
*/
static void _e2p_ren_stop (E2_RenDialogRuntime *rt)
{
	g_atomic_int_set (&rt->abort, TRUE);
	if (rt->question != NULL)
		gtk_dialog_response (GTK_DIALOG (rt->question), E2_RESPONSE_NOTOALL);
}
/**
@brief dialog "destroy" callback
The dialog isn't destroyed before its task ends, except if the task is cancelled
or the program ends
*/
static void _e2p_ren_destroy_cb (GtkWidget *dialog, E2_RenDialogRuntime *rt)
{
	rt->closed = TRUE;
	_e2p_ren_stop (rt);
}
/**
@brief dialog "delete-event" callback
The event causes also a response, which is handled before this
@return TRUE always, so that gtk doesn't destroy the dialog
*/
static gboolean _e2p_ren_delete_cb (GtkWidget *dialog, GdkEvent *event,
	gpointer data)
{
	return TRUE;
}
/**
@brief dialog response callback

Any response ends the wait of the task's thread, which then does what's requested
here

@param dialog the dialog where the response was triggered
@param response the response for the clicked button
@param rt pointer to dialog data struct

@return
*/
static void _e2p_ren_response_cb (GtkDialog *dialog, gint response,
	E2_RenDialogRuntime *rt)
{
	switch (response)
	{
		case E2_RESPONSE_USER1:	//rename
			if (!rt->working && !rt->closed)
			{
				g_atomic_int_set (&rt->abort, FALSE);
				rt->requested = TRUE;
				//the task's thread needs a moment to begin
				gtk_widget_set_sensitive (rt->start_button, FALSE);
			}
			break;
		case E2_RESPONSE_USER2:	//help
			NEEDCLOSEBGL
			e2_utils_show_help ("rename plugin"); //no translation unless help doc is translated
			gtk_widget_grab_focus (rt->dialog);
			NEEDOPENBGL
			break;
		case E2_RESPONSE_NOTOALL: //stop button click or <Esc> keypress
			if (rt->working || rt->requested)
			{
				_e2p_ren_stop (rt);
				break;
			}
			//nothing to stop, so close the dialog
		default:	//close
			rt->closed = TRUE;
			_e2p_ren_stop (rt);
			break;
	}
}

  /***********************/
 /*** widget creation ***/
/***********************/

/**
@brief create and show a toggle in a specified container

@param box the widget into which the button is to be placed
@param label  translated string for the button label
@param state T/F initial state of the toggle
@param callback the button's "toggled" signal callback function
@param f enumerated value of flag to be associated with the button
@param rt ptr to dialog data struct

@return the button widget (UNUSED, now)
*/
static GtkWidget *__e2p_ren_create_toggle_button (GtkWidget *box,
	gchar *label, gboolean state, void (*callback)(GtkToggleButton*,gpointer),
	renflag_t f, E2_RenDialogRuntime *rt)
{
  GtkWidget *button = e2_button_add_toggle (box, TRUE, state, label,
	NULL, FALSE, E2_PADDING_XSMALL, callback, (gpointer) f);
  g_object_set_data (G_OBJECT (button), "e2-runtime", rt);
  return button;
}
/**
@brief create and show a grouped toggle in a specified container

@param box the widget into which the button is to be placed
@param leader widget for the 'leader' of the group, or NULL if this is the leader
@param label translated string for the button label
@param f enumerated value of flag to be associated with the button
@param rt ptr to dialog data struct

@return the button widget
*/
static GtkWidget *_e2p_ren_create_toggle_grouped_button (GtkWidget *box,
	GtkWidget *leader, gchar *label, renflag_t f, E2_RenDialogRuntime *rt)
{
	gboolean state = _e2p_ren_get_flag (f, rt);
	GtkWidget *button = __e2p_ren_create_toggle_button
		(box, label, state, _e2p_ren_grouptoggle_cb, f, rt);
	GtkWidget *leadptr;
	GSList *members;
	if (leader == NULL)
	{  //this is the leader of a new group
		leadptr = button;  //leader points to self
		members = NULL;	//start a new list
		rt->groups = g_slist_append (rt->groups, button);  //remember it, for cleaning up
	}
	else
	{  //this is a group member
		leadptr = leader;  //point to group leader, which has list
		members = g_object_get_data (G_OBJECT (leader), "group_members");
	}
	members = g_slist_append (members, button);
	g_object_set_data (G_OBJECT (leadptr), "group_members", members);
	g_object_set_data (G_OBJECT (button), "group_leader", leadptr);
	return button;
}
/**
@brief create and show a toggle in a specified container

@param box the widget into which the button is to be placed
@param label  translated string for the button label
@param state T/F initial state of the toggle
@param f enumerated value of flag to be associated with the button
@param rt pointer to dialog data struct

@return the button widget
*/
static GtkWidget *_e2p_ren_create_toggle_button (GtkWidget *box, gchar *label,
	renflag_t f, E2_RenDialogRuntime *rt)
{
	gboolean state = _e2p_ren_get_flag (f, rt);
	GtkWidget *button = __e2p_ren_create_toggle_button
		(box, label, state, _e2p_ren_toggle_cb, f, rt);
	return button;
}
/**
@brief create and show a 'leader' radio button in a specified container
The initial button-state is set to value of @a f, it may be toggled by other
group members
@param box the widget into which the button is to be placed
@param label  translated string for the button label
@param f enumerated value of flag to be associated with the button
@param rt pointer to dialog data struct

@return the button widget
*/
static GtkWidget *_e2p_ren_create_radio_button (GtkWidget *box, gchar *label,
	renflag_t f, E2_RenDialogRuntime *rt)
{
  GtkWidget *button = e2_button_add_radio (box, label, NULL, _e2p_ren_get_flag (f, rt),
	TRUE, E2_PADDING_XSMALL, _e2p_ren_toggle_cb, (gpointer) f);
  g_object_set_data (G_OBJECT (button), "e2-runtime", rt);

  return button;
}
/**
@brief create and show a radio btn in a specified container
The intial button-state is set to the value of @a f
@param box the widget into which the button is to be placed
@param leader the radio button widget that 'leads' the group
@param label  translated string for the button label
@param f enumerated value of flag to be associated with the button
@param rt pointer to dialog data struct

@return the button widget
*/
static GtkWidget *_e2p_ren_create_radio_grouped_button (GtkWidget *box, GtkWidget *leader,
	gchar *label, renflag_t f, E2_RenDialogRuntime *rt)
{
  GSList *group = gtk_radio_button_get_group (GTK_RADIO_BUTTON (leader));
  GtkWidget *button = e2_button_add_radio (box, label, group, _e2p_ren_get_flag (f, rt),
	TRUE, E2_PADDING_XSMALL, _e2p_ren_toggle_cb, (gpointer) f);
  g_object_set_data (G_OBJECT (button), "e2-runtime", rt);

  return button;
}
/* *
@brief  create and show a file selection widget for identifying the search-root dir

@param title string used for file selection widget title
@param ok ptr to void ok-callback for the widget
@param cancel  ptr to void cancel-callback for the widget
@param rt ptr to find data struct

@return the file selection widget
*/
/* UNUSED
static GtkWidget *_e2p_ren_create_filesel (gchar *title, void (*ok)(GtkWidget *, E2_FindDialogRuntime *),
	       void(*cancel)(GtkWidget *, E2_FindDialogRuntime *), E2_FindDialogRuntime *rt )
{
  GtkWidget *wid = gtk_file_selection_new (title);
  g_signal_connect (G_OBJECT (GTK_FILE_SELECTION (wid)->ok_button),
		     "clicked", G_CALLBACK (ok), rt);
  g_signal_connect (G_OBJECT (GTK_FILE_SELECTION (wid)->cancel_button),
		     "clicked", G_CALLBACK (cancel), rt);
  return wid;
} */
/**
@brief establish and show rename dialog
Operation is queued, even though it does not necessarily work on either
displayed filelist.
@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE if action completed successfully, else FALSE
*/
static gboolean _e2p_rename_dialog_create (gpointer from, E2_ActionRuntime *art)
{
	return (e2_task_do_task (E2_TASK_RENAME, art, from,
		_e2p_renameQ, NULL));
}
/**
@brief clean up at the end of the task, or if it's cancelled
Expects BGL open
@param rt ptr to dialog data struct

@return
*/
static void _e2p_ren_cleanup (E2_RenDialogRuntime *rt)
{
	GSList *member;
	CLOSEBGL
	if (rt->norefresh)
		e2_filestore_enable_refresh ();
#ifdef E2_RENCHOOSER
	//the chooser may not have been created yet, prevent that from now on
	g_object_set_data (G_OBJECT (rt->dialog), "e2-runtime", NULL);
	g_free (rt->chooser_startdir);
#endif
	//rt->groups is a list of "leader" buttons in the dialog
	for (member = rt->groups; member != NULL; member = member->next)
		g_slist_free (g_object_get_data (G_OBJECT (member->data), "group_members"));
	g_slist_free (rt->groups);
	gtk_widget_destroy (rt->dialog);
	g_object_unref (G_OBJECT (rt->dialog));
	OPENBGL
}
static gboolean _e2p_renameQ (E2_ActionTaskData *qed)
{
	E2_RenDialogRuntime rt;
	memset (&rt, 0, sizeof(E2_RenDialogRuntime));

	rt.status = qed->status;	//enable status changes on-the-fly
	//don't need to be considered active while simply showing the dialog
	*qed->status = E2_TASK_PAUSED;
	//create dialog, this is a task-thread, so keep other threads away from gtk
	CLOSEBGL
	rt.dialog = e2_dialog_create (_("rename items"), NULL, (ResponseFunc)_e2p_ren_response_cb, &rt, NULL);
	g_signal_connect (G_OBJECT (rt.dialog), "delete-event", G_CALLBACK (_e2p_ren_delete_cb), NULL);
	g_signal_connect (G_OBJECT (rt.dialog), "destroy", G_CALLBACK (_e2p_ren_destroy_cb), &rt);
	g_object_ref (G_OBJECT (rt.dialog));
	pthread_cleanup_push ((gpointer)_e2p_ren_cleanup, &rt);
	//populate it with widgets
	GtkWidget *dialog_vbox, *hbox;
	dialog_vbox =
#ifdef USE_GTK2_14
		gtk_dialog_get_content_area (GTK_DIALOG (rt.dialog));
#else
		GTK_DIALOG (rt.dialog)->vbox;
#endif
	e2_widget_add_mid_label (dialog_vbox, _("Search for items:"), 0.02, TRUE, 0);
	GtkWidget *radio = _e2p_ren_create_radio_button (dialog_vbox, _("any_where"),
		SEARCH_ALL_P, &rt);
	hbox = e2_widget_add_box (dialog_vbox, TRUE, 0, FALSE, TRUE, E2_PADDING);
	rt.active_button =
	_e2p_ren_create_radio_grouped_button (hbox, radio, _("in _active directory"),
		SEARCH_CURRENT_P, &rt);
	_e2p_ren_create_radio_grouped_button (hbox, radio, _("in _other directory"),
		SEARCH_OTHER_P, &rt);
#ifdef E2_RENCHOOSER
	rt.chooser_box = e2_widget_add_box (dialog_vbox, FALSE, 0, FALSE, FALSE, E2_PADDING);
#endif
	_e2p_ren_create_radio_grouped_button (
#ifdef E2_RENCHOOSER
		rt.chooser_box,
#else
		dialog_vbox,
#endif
		radio, _("in _directory"), SEARCH_THIS_P, &rt);
/* DO THIS IN IDLE CALLBACK TO PREVENT CRASH
#ifdef E2_RENCHOOSER
	const gchar *message = _("Choose directory");
	rt.chooser_button =
	gtk_file_chooser_button_new (message, GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER);
	gtk_file_chooser_set_show_hidden (GTK_FILE_CHOOSER (rt.chooser_button), TRUE);

	gchar *local = qed->currdir;
	gchar *s = local + strlen (local) - sizeof(gchar);
	if (s > local && *s == G_DIR_SEPARATOR)
		*s = '\0';
	gtk_file_chooser_set_current_folder (GTK_FILE_CHOOSER (rt.chooser_button), local);
	if (s > local && *s == '\0')
		*s = G_DIR_SEPARATOR;
	e2_widget_set_safetip (rt.chooser_button, message);
	g_signal_connect (G_OBJECT (rt.chooser_button), "current-folder-changed",
		G_CALLBACK (_e2p_rename_choose_directory_cb), &rt);

	gtk_box_pack_end (GTK_BOX (hbox), rt.chooser_button, FALSE, FALSE, 0);
	gboolean state = _e2p_ren_get_flag (SEARCH_THIS_P, &rt);
	gtk_widget_set_sensitive (rt.chooser_button, state);
#endif
*/
	rt.directory = e2_combobox_add (dialog_vbox, FALSE, E2_PADDING_XSMALL,
		(ActivateFunc)_e2p_ren_activation_cb, &rt, &dir_history,
		E2_COMBOBOX_HAS_ENTRY | E2_COMBOBOX_FOCUS_ON_CHANGE);
//#ifndef E2_RENCHOOSER
	gboolean state = _e2p_ren_get_flag (SEARCH_THIS_P, &rt);
//#endif
	gtk_widget_set_sensitive (rt.directory, state);	//later toggled if corresponsing radio is selected
	//handle path completion
	g_signal_connect (G_OBJECT
#ifdef USE_GTK2_14
		(gtk_bin_get_child (GTK_BIN (rt.directory))),
#else
		(GTK_BIN (rt.directory)->child),
#endif
		"key-press-event", G_CALLBACK (_e2p_ren_key_press2_cb), NULL);

#ifdef E2_RENCHOOSER
	//to avoid crash, must setup chooser in main thread
	rt.chooser_startdir = g_strdup (qed->currdir);
	gchar *s = rt.chooser_startdir + strlen (rt.chooser_startdir) - sizeof(gchar);
	if (s > rt.chooser_startdir && *s == G_DIR_SEPARATOR)
		*s = '\0';
	g_object_set_data (G_OBJECT (rt.dialog), "e2-runtime", &rt);
	g_idle_add_full (G_PRIORITY_HIGH_IDLE, (GSourceFunc)_e2p_ren_add_chooser,
		g_object_ref (G_OBJECT (rt.dialog)), NULL);
#endif

	rt.recurse_button =
	_e2p_ren_create_toggle_button (dialog_vbox, _("R_ecurse subdirectories"),
		SEARCH_SUBDIRS_P, &rt);
	e2_widget_add_separator (dialog_vbox, TRUE, 0);

	hbox = e2_widget_add_box (dialog_vbox, TRUE, 0, FALSE, FALSE, E2_PADDING);
	radio = _e2p_ren_create_radio_button (hbox, _("_Selected items"),
		OLD_SEL_P, &rt);
	hbox = e2_widget_add_box (dialog_vbox, TRUE, 0, FALSE, FALSE, E2_PADDING);
	rt.wild_button =
	_e2p_ren_create_radio_grouped_button (hbox, radio, _("Match _exact/wildcard"),
		OLD_WILD_P, &rt);
	_e2p_ren_create_radio_grouped_button (hbox, radio, _("Match regular e_xpression"),
		OLD_REGEX_P, &rt);

	hbox = e2_widget_add_box (dialog_vbox, TRUE, 0, FALSE, FALSE, 0);
	GtkWidget *wid =
	e2_widget_add_mid_label (hbox, _("Current name is like this:"), 0.0, FALSE, E2_PADDING);
	GtkSizeGroup *same = gtk_size_group_new (GTK_SIZE_GROUP_HORIZONTAL);
	gtk_size_group_add_widget (same, wid);

	rt.pattern = e2_combobox_add (hbox, TRUE, E2_PADDING_XSMALL,
		(ActivateFunc)_e2p_ren_activation_cb, &rt, &pattern_history,
		E2_COMBOBOX_HAS_ENTRY | E2_COMBOBOX_FOCUS_ON_CHANGE);
	gtk_entry_set_text (
#ifdef USE_GTK2_14
		GTK_ENTRY (gtk_bin_get_child (GTK_BIN (rt.pattern))),
#else
		GTK_ENTRY (GTK_BIN (rt.pattern)->child),
#endif
		"(.*)");
	state = _e2p_ren_get_flag (OLD_SEL_P, &rt);
	gtk_widget_set_sensitive (rt.pattern, !state);	//later toggled if corresponsing radio is selected

	e2_widget_add_separator (dialog_vbox, TRUE, 0);

	hbox = e2_widget_add_box (dialog_vbox, TRUE, 0, FALSE, FALSE, E2_PADDING);
/*	radio = _e2p_ren_create_radio_button (hbox, _("New name is _upper case"),
		NEW_UPPER_P, &rt);
	_e2p_ren_create_radio_grouped_button (hbox, radio, _("New name is _lower case"),
		NEW_LOWER_P, &rt);
	hbox = e2_widget_add_box (vbox, TRUE, 0, FALSE, FALSE, E2_PADDING);
	_e2p_ren_create_radio_grouped_button (hbox, radio, _("_New name is like this:"),
		NEW_THIS_P, &rt);
*/	radio = _e2p_ren_create_toggle_grouped_button (hbox, NULL,
		_("New name is _upper case"), NEW_UPPER_P, &rt);
	_e2p_ren_create_toggle_grouped_button (hbox, radio,
		_("New name is _lower case"), NEW_LOWER_P, &rt);
	hbox = e2_widget_add_box (dialog_vbox, TRUE, 0, FALSE, FALSE, E2_PADDING);
	wid = _e2p_ren_create_toggle_button (hbox, _("_New name is like this:"),
		NEW_THIS_P, &rt);
	gtk_size_group_add_widget (same, wid);
	g_object_unref (G_OBJECT (same));
	rt.newpattern = e2_combobox_add (hbox, TRUE, E2_PADDING_XSMALL,
		(ActivateFunc)_e2p_ren_activation_cb, &rt, &newpattern_history,
		E2_COMBOBOX_HAS_ENTRY | E2_COMBOBOX_FOCUS_ON_CHANGE);
	state = _e2p_ren_get_flag (NEW_THIS_P, &rt);
	gtk_widget_set_sensitive (rt.newpattern, state);	//later toggled if corresponsing radio is selected
	//  gtk_entry_set_text (GTK_ENTRY (rt->newpattern), "\\1");  //FIXME utf-8
	//  g_object_set_data (G_OBJECT (rt->newpattern), "reset_yourself", reset_entry);
	e2_widget_add_separator (dialog_vbox, TRUE, 0);
	_e2p_ren_create_toggle_button (dialog_vbox, _("Con_firm before each rename"),
		CONFIRM_P, &rt);

	//add action buttons in the order that they will appear
	rt.help_button =
	e2_dialog_add_custom_button_full
		(rt.dialog, FALSE, E2_RESPONSE_USER2, _("_Help"), STOCK_NAME_HELP,
		_("Get advice on rename options"), NULL, NULL);
	E2_Button stop_btn = { _("_Stop"), STOCK_NAME_STOP, _("Stop the current search"),
		E2_BTN_TIPPED, 0, E2_RESPONSE_NOTOALL };
	rt.stop_button = e2_dialog_add_defined_button (rt.dialog, &stop_btn);
	//de-sensitize stop btn, at this stage
	gtk_widget_set_sensitive (rt.stop_button, FALSE);
	E2_Button close_btn = E2_BUTTON_CLOSE;
	close_btn.showflags |= E2_BTN_DEFAULT;
	e2_dialog_add_defined_button (rt.dialog, &close_btn);
	rt.start_button =
	e2_dialog_add_custom_button_full (rt.dialog, FALSE,
		E2_RESPONSE_USER1, _("_Rename"),
		STOCK_NAME_CONVERT, _("Begin renaming"), NULL, NULL);
	e2_dialog_set_negative_response (rt.dialog, E2_RESPONSE_NOTOALL);

	if (!_e2p_ren_get_flag (OLD_SEL_P, &rt))
		gtk_widget_grab_focus (
#ifdef USE_GTK2_14
			gtk_bin_get_child (GTK_BIN (rt.pattern))
#else
			GTK_BIN (rt.pattern)->child
#endif
		);

	e2_dialog_setup (rt.dialog, app.main_window);

	//block actions Q until user closes
	e2_dialog_run (rt.dialog, NULL, E2_DIALOG_BLOCKED);
	while (!rt.closed)
	{
		if (rt.requested)
		{
			rt.requested = FALSE;
			_e2p_ren_rename (&rt);
			if (rt.closed)
				break;
			gtk_window_present (GTK_WINDOW (rt.dialog));
		}
		e2_dialog_wait (rt.dialog, TRUE, TRUE, FALSE, FALSE);
	}
	gtk_widget_grab_focus (curr_view->treeview);
	OPENBGL
	pthread_cleanup_pop (1);

	return TRUE;
}

/**
@brief plugin initialization function, called by main program

@param mode flags enumerating what sort of init to perform

@return Plugin*, with refcount 1 if @a mode included runtime setup and that succeeded
*/
Plugin *init_plugin (E2PInit mode)
{
	PLUGINIT_ONE_START(_A(1),_("renext"),_e2p_rename_dialog_create,
		_("_Rename.."),
		_("Rename items, using wildcards or regular-expressions"),
		"plugin-"ANAME E2ICONTB)

	if (!e2_cache_check ("rename-flags"))
	{
		//initialise TRUE flags
		flags[SEARCH_CURRENT_P] = TRUE;
		flags[OLD_WILD_P] = TRUE;
		flags[NEW_THIS_P] = TRUE;
		flags[CONFIRM_P] = TRUE;
	}
	e2_cache_array_register ("rename-flags", MAX_RENFLAGS, flags, flags);

	//ensure that radio-button flags are consistent
	renflag_t checks[4] = {	SEARCH_ALL_P, SEARCH_CURRENT_P, SEARCH_OTHER_P, SEARCH_THIS_P };
	_e2p_ren_clean_flags (checks, 4, 1);
	checks[0] = OLD_SEL_P;
	checks[1] = OLD_WILD_P;
	checks[2] = OLD_REGEX_P;
	_e2p_ren_clean_flags (checks, 3, 0);

	dir_history = NULL;	//set by the cache, if any
	e2_cache_list_register ("rename-dir-history", &dir_history);
	pattern_history = NULL;	//set by the cache, if any
	e2_cache_list_register ("rename-oldpattern-history", &pattern_history);
	newpattern_history = NULL;	//set by the cache, if any
	e2_cache_list_register ("rename-newpattern-history", &newpattern_history);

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
	if (ret)
	{
		//backup the cache data
		e2_cache_unregister ("rename-flags");
		e2_cache_unregister ("rename-dir-history");
		e2_cache_unregister ("rename-oldpattern-history");
		e2_cache_unregister ("rename-newpattern-history");
		//cleanup
		e2_list_free_with_data (&dir_history);
		e2_list_free_with_data (&pattern_history);
		e2_list_free_with_data (&newpattern_history);
	}
	return ret;
}
