/* $Id: e2_complete.c 2740 2013-08-30 06:51:48Z tpgww $

Copyright (C) 2004-2017 tooar <tooar@emelfm2.net>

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
@file src/command/complete/e2_complete.c
@brief string auto completion

This file contains functions to auto-complete strings, e.g. in a command
line or dir line. It has a registry which makes it possible to add new
completion checks. The type of the completion is then choosen from the
registry when completing strings.
*/

#include "e2_complete.h"
#include "e2_command_quoting.h"
#include <string.h>
#include <glob.h>


static GList *checks = NULL;

  /*****************/
 /***** utils *****/
/*****************/

/**
@brief check whether a competion of the kind associated with @a rt is applicable, for the current competion request
@param flags bitflags in accord with the type(s) of competion to be done for the current request
@param rt pointer to E2_CompleteRuntime data struct for a registered completion check
@return TRUE if @a rt relates to a completion that is to be used in this completion request
*/
/*static gboolean _e2_complete_should_check (E2_CompleteFlags flags, E2_CompleteRuntime *rt)
{
	return (flags & rt->flags);
}*/
/**
@brief find the word in @a line that should be completed
In a command, that's the text between the last space or tab which isn't quoted or
escaped, and the cursor. So the word is empty if the cursor is after a space.
Otherwise it's all of the text before the cursor.
@param line utf8 string containing the line to be checked
@param pos the current cursor position (characters) in @a line
@param flags bit-flags, E2_COMPLETE_FLAG_DONT_ESCAPE if @a line isn't a command
@param word store for the newly-allocated word, without quotes and escapes

@return newly-allocated copy of the part of @a line before the word, maybe ""
*/
static gchar *_e2_complete_find_word (const gchar *line, gint pos,
	E2_CompleteFlags flags, gchar **word)
{
	gchar *str = g_strndup (line, g_utf8_offset_to_pointer (line, pos) - line);
	if (flags & E2_COMPLETE_FLAG_DONT_ESCAPE)
	{
		*word = e2_utf8_unescape (str, ' ');
		g_free (str);
		return g_strdup ("");
	}
	gchar *start = str, *next;
	while (TRUE)
	{
		next = e2_utils_bare_strchr (start, ' ');
		gchar *tab = e2_utils_bare_strchr (start, '\t');
		if (next == NULL || (tab != NULL && tab < next))
			next = tab;
		if (next == NULL)
			break;
		start = next + 1;
	}
	*word = e2_command_unquote_word (start);
	*start = '\0';
	return str;
}
/**
@brief get the form of @a text which is one word of a command
@param text utf8 string, a completed name or a part of that

@return newly-allocated string
*/
static gchar *_e2_complete_quote (const gchar *text)
{
	const gchar *p;
	for (p = text; *p != '\0'; p++)
	{
		if (strchr ("'\"\\$`;&|<>()*?[]{}%", *p) != NULL || g_ascii_iscntrl (*p))
			break;
	}
	if (*p != '\0' || (*text != '\0' && strchr ("~#!", *text) != NULL))
		return e2_command_quote_name (text, '\0');
	return e2_utf8_escape (text, ' ');
}
/**
@brief compare function for sorting found items, with equal ones side by side
*/
static gint _e2_complete_compare (const gchar *a, const gchar *b)
{
	gint result = g_utf8_collate (a, b);
	return (result != 0) ? result : strcmp (a, b);
}

/**
@brief store data for a string-completion "method"
@param priority priority assigned to the method (not actually used)
@param flags bit-flags indicating type of match(es) etc
@param func the function which does the completion for the method
@param data pointer to data to be sent to @a func
@return
*/
static void _e2_complete_register_method (guint priority, E2_CompleteFlags flags,
	guint (*func)(gchar*,gchar*,gint,GList**,E2_CompleteFlags*,gpointer,guint),
	gpointer data)
{
	E2_CompleteRuntime *rt = ALLOCATE (E2_CompleteRuntime);	//FIXME never deallocated
	CHECKALLOCATEDWARN (rt, return);
	rt->priority = priority;
	rt->flags = flags;
	rt->func = func;
	rt->data = data;
	checks = g_list_append (checks, rt);
}

  /*******************/
 /***** methods *****/
/*******************/
//other methods are in separate files
/**
@brief create list of files (and non-files) that are valid completions of @a word
Only native completions are suported.
The string to be completed extends from after the ' ' (if any) preceding
the cursor position @a pos, to that position. But if @a pos = 0, the string
will be empty
If the string in question is from a dirline, the corresponding directory
is scanned for completions
For a dirline, @a line = @a word
This function temporarily changes the filesystem CWD

@param line utf8 string containing the whole line to be completed
@param word utf8 string, copy of part of @a line with the 'word' to be completed
@param pos 0-based index of cursor position (characters, not bytes) in @a line
@param found pointer to list to record matching items, must be initialized by caller
@param flags pointer to bit-flags indicating type of match (dirs or files)
@param data discretionary data pointer
@param pane enumerator of pane to be used for getting dir string 1,2,0=current

@return the number of successful matches
*/
guint _e2_complete_files (gchar *line, gchar *word, gint pos, GList **found,
	E2_CompleteFlags *flags, gpointer data, guint pane)
{
	printd (DEBUG, "_e2_complete_files (line:%s,word:%s,pos:%d,found:_,flags:%d,data:_)",
		line, word, pos, *flags);
	gchar *path, *pattern_local;
#ifdef E2_VFS
	PlaceInfo *spacedata;
	switch (pane)
	{
		case E2PANE1:
			spacedata = app.pane1.view.spacedata;
			break;
		case E2PANE2:
			spacedata = app.pane2.view.spacedata;
			break;
		default:
			spacedata = curr_view->spacedata;
			break;
	}
	if (spacedata != NULL)
		return 0;	//no completion ATM for non-local places
#ifdef E2_VFSTMP
	make this work ?
#endif
#endif
	if (!g_path_is_absolute (word)
#ifdef E2_VFSTMP
		&& spacedata == NULL //cd only for native filesystem
#endif
		)
	{
		switch (pane)
		{
			case E2PANE1:
				path = app.pane1.view.dir;
				break;
			case E2PANE2:
				path = app.pane2.view.dir;
				break;
			default:
				path = curr_view->dir;
				break;
		}
		if (!e2_fs_chdir (path E2_ERR_NONE()))
			return 0;
	}

#ifdef VFS_TMP
	//FIXME use dir foreach func with callback to g_pattern_match*
#endif
	guint count = 0;
	//look for items whose name really starts with the word, and only if there are
	//none, take any wildcards in the word as such
	GString *pattern = g_string_new (NULL);
	pattern_local = F_FILENAME_TO_LOCALE (word);
	const gchar *p;
	for (p = pattern_local; *p != '\0'; p++)
	{
		if (strchr ("*?[\\", *p) != NULL)
			g_string_append_c (pattern, '\\');
		g_string_append_c (pattern, *p);
	}
	g_string_append_c (pattern, '*');
	glob_t matches;
	gint result = glob (pattern->str, GLOB_MARK, NULL, &matches);	//this does not support vfs matching
	if (result == GLOB_NOMATCH && strpbrk (pattern_local, "*?[") != NULL)
	{
		globfree (&matches);
		g_string_assign (pattern, pattern_local);
		g_string_append_c (pattern, '*');
		result = glob (pattern->str, GLOB_MARK, NULL, &matches);
	}
	if (result == 0)
	{
		guint i;
		gboolean dirs = (*flags & E2_COMPLETE_FLAG_DIRS) && (!(*flags & E2_COMPLETE_FLAG_FILES));
		gboolean files = (*flags & E2_COMPLETE_FLAG_FILES) && (!(*flags & E2_COMPLETE_FLAG_DIRS));
		for (i = 0; i < matches.gl_pathc; i++)
		{
			if (dirs)
			{
				if (!g_str_has_suffix (matches.gl_pathv[i], G_DIR_SEPARATOR_S))
					continue;
			}
			else if (files)
			{
				if (g_str_has_suffix (matches.gl_pathv[i], G_DIR_SEPARATOR_S))
					continue;
			}
			*found = g_list_append (*found, D_FILENAME_FROM_LOCALE (matches.gl_pathv[i]));
			count++;
		}
	}
	globfree (&matches);

	//only relevant for native filesystem
//#ifdef E2_VFS
//	if (spacedata == NULL)
//#endif
		e2_fs_chdir (curr_view->dir E2_ERR_NONE());
	g_string_free (pattern, TRUE);
	F_FREE (pattern_local, word);

	return count;
}
/* *
@brief create list of text strings (maybe multi-line) that are valid completions of @a word
Only native completions are suported.
The string to be completed extends from after the ' ' (if any) preceding the
cursor position @a pos, to that position. But if @a pos = 0, the string will be
empty
This is not intended to be used for dirlines
ATM works only for bash
@param line utf8 string containing the whole line to be completed
@param word utf8 string, copy of part of @a line with the 'word' to be completed
@param pos 0-based index of cursor position (characters, not bytes) in @a line
@param found pointer to list to record matching items, must be initialised by caller
@param flags pointer to bit-flags indicating type of match (dirs or files)
@param data discretionary data pointer
@param pane enumerator of pane to be used for getting dir string 1,2,0=current

@return the number of successful matches
*/
/* FOR BASH NO WAY TO TRIGGER THE FULL COMPLETION, JUST GETS FILES OR DIRS
guint _e2_complete_shell (gchar *line, gchar *word, gint pos, GList **found,
	E2_CompleteFlags *flags, gpointer data, guint pane)
{
	printd (DEBUG, "complete_shell (line:%s,word:%s,pos:%d,found:_,flags:%d,data:_)",
		line, word, pos, *flags);
	if (pos == 0)	//nothing to complete
		return 0;
	//FIXME tailor command, use whole line as needed
	gchar *shellcmd = g_find_program_in_path ("bash");
	if (shellcmd == NULL)
		return 0;
	gboolean iscmd = !strcmp (line, word);	//are we doing command or arg ?
	gchar *local = (iscmd) ? F_FILENAME_TO_LOCALE (word):
							 e2_utf8_to_locale (word);
	gchar *command = g_strdup_printf (
		"%s -c 'compgen -o bashdefault %s %s'", shellcmd, (iscmd) ? "-c" : "-c -d", local);
	guint count = 0;
	gpointer results;
	if (e2_fs_get_command_output (command, &results))
	{
		gchar **match;
		gchar **split = g_strsplit ((gchar *)results, "\n", -1);
		for (match = split; *match != NULL; match++)
		{
			if (**match != '\0')
			{
				//CHECKME sometimes lines-join etc
				//assume file/dir at start of command
				gchar *utf = (iscmd) ?
					D_FILENAME_FROM_LOCALE (*match) : e2_utf8_from_locale (*match);
				if (utf != NULL)
				{
					*found = g_list_prepend (*found, utf);
					count++;
				}
			}
		}
		if (count > 1)
			*found = g_list_reverse (*found);
		g_free (results);
		g_strfreev (split);
	}
	g_free (shellcmd);
	g_free (command);
	if (local != word)
		g_free (local);
	return count;
}
*/

  /******************/
 /***** public *****/
/******************/
/**
@brief create sorted list of strings which complete @a complete
@param complete pointer to utf8 string containing the text to be completed
@param pos pointer to 0-based index of cursor position (characters) in @a line
@param found pointer to list of matching strings, need not be initialised by caller
@param flags bit-flags indicating type of match(es) etc
@param pane enumerator of pane to be used for getting dir string 1,2,0=current

@return the number of successful matches
*/
guint e2_complete_str (gchar **complete, gint *pos, GList **found,
	E2_CompleteFlags flags, guint pane)
{
	gchar *word;
	gchar *part1 = _e2_complete_find_word (*complete, *pos, flags, &word);

	*found = NULL;
	guint (*func) (gchar*,gchar*,gint,GList**,E2_CompleteFlags*,gpointer,guint);
	gboolean all = flags & E2_COMPLETE_FLAG_ALL;
	guint count = 0;
	GList *member;
	//CHECKME search on the basis of completion priority as distinct from registration order ??
	for (member = checks; member != NULL; member = member->next)
	{
		E2_CompleteRuntime *crt = (E2_CompleteRuntime *)member->data;
		if (all || (flags & crt->flags))
		{
			func = crt->func;
			gint cur = func (*complete, word, *pos, found, &flags, crt->data, pane);
			count += cur;
			if (flags & E2_COMPLETE_FLAG_STOP)
				break;
		}
	}

	if (count > 1)
	{
		*found = g_list_sort (*found, (GCompareFunc) _e2_complete_compare);
		//an item may have been found in more than one way
		for (member = *found; member->next != NULL; )
		{
			if (strcmp (member->data, member->next->data) == 0)
			{
				g_free (member->next->data);
				*found = g_list_delete_link (*found, member->next);
				count--;
			}
			else
				member = member->next;
		}
	}

	if (*found != NULL)
	{
		//get what all items have in common
		gchar *repl = g_strdup ((*found)->data);
		for (member = (*found)->next; member != NULL; member = member->next)
		{
			const gchar *other = member->data;
			gchar *s = repl;
			while (*s != '\0' && g_utf8_get_char (s) == g_utf8_get_char (other))
			{
				s = g_utf8_next_char (s);
				other = g_utf8_next_char (other);
			}
			*s = '\0';
		}
		if (*repl != '\0')
		{
			gchar *part2 = g_utf8_offset_to_pointer (*complete, *pos);
			gchar *tmp = (flags & E2_COMPLETE_FLAG_DONT_ESCAPE) ?
				g_strdup (repl) : _e2_complete_quote (repl);
			gchar *comp_new = g_strconcat (part1, tmp, part2, NULL);
			*pos = g_utf8_strlen (part1, -1) + g_utf8_strlen (tmp, -1);
			g_free (tmp);
			g_free (*complete);
			*complete = comp_new;
		}
		g_free (repl);
	}

	g_free (part1);
	g_free (word);
	return count;
}
/**
@brief initialize the auto completion system

These registrations are not config options, and do not appear in the
config dialog, or anywhere else in the UI. They are not really actions, either

@return
*/
void e2_complete_init (void)
{
	RUN_ONCE_CHECK ();

	checks = NULL;

	//register default methods
	/*NOTE that the order of registration is relevant to option
	 E2_COMPLETE_FLAG_STOP which can be set at any time
	 These are registered in priority order, tho' priority is not explicitly
	 examined, now */
#ifdef E2_FS_MOUNTABLE
	_e2_complete_register_method (5, E2_COMPLETE_FLAG_MOUNT,
//	"filesystems", "default", NULL, _("complete filesystems in (u)mount commands"), UNUSED
		e2_complete_mount, NULL);
#endif
	_e2_complete_register_method (10, E2_COMPLETE_FLAG_PATH,
//	"executables from path", "default", NULL, _("search active directory or PATH for matching items"),  UNUSED
		e2_complete_path, NULL);
	_e2_complete_register_method (100, E2_COMPLETE_FLAG_FILES | E2_COMPLETE_FLAG_DIRS,
// "files & directories", "default", NULL, _("complete file and directory names"), UNUSED
		_e2_complete_files, NULL);
/*NOT WORKING AS WANTED
	_e2_complete_register_method (150, E2_COMPLETE_FLAG_SHELL,
// "shell", "default", NULL, _("use external shell tocomplete"), UNUSED
		_e2_complete_shell, NULL);
*/
}
/**
@brief cleanup auto completion data

@return
*/
void e2_complete_clear (void)
{
	GList *member;
	for (member = checks; member != NULL; member = member->next)
		DEALLOCATE (E2_CompleteRuntime, (E2_CompleteRuntime *)member->data);
}
