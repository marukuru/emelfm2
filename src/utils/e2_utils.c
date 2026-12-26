/* $Id: e2_utils.c 3091 2015-08-25 07:06:10Z tpgww $

Copyright (C) 2003-2017 tooar <tooar@emelfm2.net>
Portions copyright (C) 1999 Michael Clark.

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
#include <string.h>
#include <signal.h>
#include <time.h>
#include <langinfo.h>
#include <pwd.h>
#ifdef E2_MAGIC
# include <dlfcn.h>
#endif
#include "e2_utils.h"
#include "e2_command_quoting.h"
#include "e2_dialog.h"
#include "e2_filestore.h"
#include "e2_task.h"

typedef struct _E2_WildData
{
	GPtrArray *names;	//utf-8 names of the path elements, without quoting
	GPtrArray *patterns;	//corresponding patterns, or NULL's if there's no wildcard
	GString *expanded;	//quoted paths which were found
	gboolean dirs;		//TRUE to find directories only
} E2_WildData;

typedef struct _E2_BtnEvent
{
	guint button;
	gdouble x_root;
	gdouble y_root;
	gint drag_threshold;
	gchar *device_name;	//event->device->name
} E2_BtnEvent;

//list of E2_BtnEvent's, for reconciling events from multiple pointers
static GList *press_events = NULL;
//static gchar *last_trashpath;
/*max msec between clicks when checking for a doubleclick
maybe replaced by gtk's value in e2_utils_update_gtk_settings()*/
guint click_interval = E2_CLICKINTERVAL;

/**
@brief setup struct with 3 NULL pointers
@return the struct, or NULL
*/
/*E2_Trio *e2_utils_trio_new (void)
{
	E2_Trio *t = ALLOCATE0 (E2_Trio);
	CHECKALLOCATEDWARN (t, );
	return t;
} */
/**
@brief setup struct with 6 NULL pointers
@return the struct, or NULL
*/
E2_Sextet *e2_utils_sextet_new (void)
{
	E2_Sextet *s = ALLOCATE0 (E2_Sextet);
	CHECKALLOCATEDWARN (s, );
	return s;
}
/**
@brief setup struct with 9 NULL pointers
@return the struct, or NULL
*/
E2_Nontet *e2_utils_nontet_new (void)
{
	E2_Nontet *n = ALLOCATE0 (E2_Nontet);
	CHECKALLOCATEDWARN (n, );
	return n;
}
/* *
@brief de-allocate struct with 3 pointers
@param t pointer to the struct to clear
@return
*/
/*void e2_utils_trio_destroy (E2_Trio *t)
{
	if (t != NULL) DEALLOCATE (E2_Trio, t);
} */
/**
@brief de-allocate struct with 6 pointers
@param s pointer to the struct to clear
@return
*/
void e2_utils_sextet_destroy (E2_Sextet *s)
{
	if (s != NULL) DEALLOCATE (E2_Sextet, s);
}
/**
@brief de-allocate struct with 9 pointers
@param n pointer to the struct to clear
@return
*/
void e2_utils_nontet_destroy (E2_Nontet *n)
{
	if (n != NULL) DEALLOCATE (E2_Nontet, n);
}
/**
@brief display error message about insufficient memory
Expects BGL to be closed
@return
*/
void e2_utils_show_memory_message (void)
{
	e2_output_print_error (_("Not enough memory! Things may not work as expected"), FALSE);
}
/**
@brief handle fatal lack of memory
Expects BGL to be open
@return never does
*/
void e2_utils_memory_error (void)
{
	g_critical ("Not enough memory");
	CLOSEBGL 	//called func expects BGL closed
	e2_main_closedown (TRUE, TRUE, TRUE); //no user-cancellation
}
/**
@brief show user help at the heading @a title
Expects BGL to be on/closed
@param title heading string (NO []) to search for in the main help doc, undefined encoding
@return
*/
void e2_utils_show_help (gchar *title)
{
	gchar *helpfile = e2_option_str_get ("usage-help-doc");
	gboolean shown = FALSE;
	if (helpfile != NULL)
	{
		gchar *local = F_FILENAME_TO_LOCALE (helpfile);
#ifdef E2_VFS
		VPATH ddata = { local, NULL };	//local helpfiles only
		if (!e2_fs_access (&ddata, R_OK E2_ERR_NONE()))
#else
		if (!e2_fs_access (local, R_OK E2_ERR_NONE()))
#endif
		{
			//setup help doc name and heading name, as parameters for command
			gchar *filepath = g_strdup_printf ("%s [%s]", local, title);
#ifdef E2_VFS
			ddata.path = filepath; //possibly mixed encoding
			e2_view_dialog_create_immediate (&ddata);
#else
			e2_view_dialog_create_immediate (filepath);
#endif
			g_free (filepath);
			shown = TRUE;
		}

		F_FREE (local, helpfile);
	}

	if (!shown)
	{
		gchar *msg = g_strdup_printf (_("Cannot read USAGE help document"));
		e2_output_print_error (msg, TRUE);
	}
}
/**
@brief convert color data to string form
@param color GdkColor or GdkRGBA color data struct
@return newly-allocated string with the color data
*/
gchar *e2_utils_color2str (GDKCOLOR *color)
{
#ifdef USE_GTK3_0
	return g_strdup_printf ("#%.2X%.2X%.2X", (guint)(color->red*255 + 0.5),
		(guint)(color->green*255 + 0.5), (guint)(color->blue*255 + 0.5));
#else
	return g_strdup_printf ("#%.2X%.2X%.2X",
		color->red/256, color->green/256, color->blue/256);
#endif
}
/**
@brief get pango markup for text which was written by the user, or by others
Such text may have markup. If that's not valid, for example because there's just
a '&' in the text, it's to be shown as it is
@param text UTF-8 string, which may have pango markup
@return newly allocated string with valid markup
*/
gchar *e2_utils_get_markup (const gchar *text)
{
	return (pango_parse_markup (text, -1, 0, NULL, NULL, NULL, NULL)) ?
		g_strdup (text) : g_markup_escape_text (text, -1);
}
/**
@brief replace all occurrences of @a old in @a str with @a new
This uses strsplit and strjoinv. No utf8 consideration.
@param str the 'haystack' string in which to search for @a old
@param old the 'needle' string which is to be repaced
@param new the replacement string for @a old
@return newly allocated string with the repacements made
*/
gchar *e2_utils_str_replace (const gchar *str, const gchar *old, const gchar *new)
{
	gchar **split = g_strsplit (str, old, -1);
	gchar *join = g_strjoinv (new, split);
	g_strfreev (split);
	return join;
}
/**
@brief put spaces between all characters in string @a str
@param str utf-8 string which is to be expanded
@return newly-allocated expanded string
*/
gchar *e2_utils_str_stretch (gchar *str)
{
	if (!g_utf8_validate (str, -1, NULL))
		return (g_strdup (str));

	gchar *retval;
	glong len;
	gunichar *conv = g_utf8_to_ucs4_fast (str, -1, &len);
	//the last ' ' is replaced by \0 so don't need memory for that
#ifdef __USE_GNU
	gunichar stretch [len * 2];
#else
	gunichar *stretch = NEW (gunichar, len * 2);
	if (stretch != NULL)
#endif
	{
		glong i, j;
		for (i = 0, j = 0; i < len; i++, j++)
		{
			stretch[j] = conv[i];
			stretch[++j] = ' ';
		}
		stretch[--j] = '\0';

		retval = g_ucs4_to_utf8 (stretch, -1, NULL, NULL, NULL);
	}
#ifndef __USE_GNU
	else
		retval = g_strdup (str);

	g_free (stretch);
#endif
	g_free (conv);
	return retval;
}
/**
@brief ellipsize the specified part of @a string if it's longer than desired
"..." is substituted for the relevant part of @a string, if that's longer than @a length
Note - for middle-position dots, @a limit >= 8
If @a limit is < 3, the returned string may be 1 or 2 chars longer than @a length
@param string utf string which may need to be shortened
@param limit the threshold length (chars, not bytes) for ellipsizing
@param position enumerator for dots at start, middle or end

@return newly-allocated string, shortened or the same as @a string
*/
gchar *e2_utils_str_shorten (gchar *string, gint limit, E2_DotMode position)
{
	g_strchug (string);	//just in case string is a path with trailing space
	glong len = g_utf8_strlen (string, -1);
	if (len > limit)
	{
		gchar *p, *s, *copy;
		glong trim = (limit > 2) ? len - limit + 3 : len - 3 ;
		if (trim > 0)
		{
			switch (position)
			{
				case E2_DOTS_START:
					p = g_utf8_offset_to_pointer (string, trim);
					return g_strconcat ("...", p, NULL);
				case E2_DOTS_END:
					s = g_strdup (string);
					p = g_utf8_offset_to_pointer (s, len - trim);
					*p = '\0';
					p = g_strconcat (s, "...", NULL);
					g_free (s);
					return p;
				default:
					p = string;
					glong gapoffset, chroffset = 0;
					//10 allows for 3 dots, 2 spaces and 5 trailing chars
					if (limit > 10)
					{
						s = string;
						while (s != NULL)
						{
							s = e2_utils_find_whitespace (s);
							if (s != NULL)
							{
								gapoffset = g_utf8_pointer_to_offset (string, s);
								if (gapoffset >= limit-10)
									break;
								p = s;	//p = start of last usable whitespace
								chroffset = gapoffset;
								s = e2_utils_pass_whitespace (s);
							}
						}
					}
					if (p == string)
					{	//no suitable gap found, break toward the middle
						chroffset = limit/2 - 2;
						p = g_utf8_offset_to_pointer (string, chroffset);
					}
					copy = g_strndup (string, (p-string));
					s = g_utf8_offset_to_pointer (string, chroffset+len-limit+3);
					p = g_strconcat (copy, " ... ", s, NULL);
					g_free (copy);
					return p;
			}
		}
	}
	return g_strdup (string);
}

/**
@brief create a string describing the local time @a when
This is thread-safe. A change of the time zone during the session is noticed only
if the caller does tzset() beforehand.
@param format format string for strftime()
@param when the time to be described

@return newly-allocated UTF-8 string, empty if the description is too long
*/
gchar *e2_utils_get_time_string (const gchar *format, time_t when)
{
	struct tm parts;
	gchar buffer[256];	//some locales have long forms, and the format can be custom

	if (localtime_r (&when, &parts) == NULL)
		//broken timestamp, with a year that can't be represented
		return g_strdup_printf ("%" G_GINT64_FORMAT, (gint64) when);
	if (strftime (buffer, sizeof (buffer), format, &parts) == 0)
		*buffer = '\0';	//without enough space, the content is undefined
	return e2_utf8_from_locale (buffer);
}

/**
@brief create a string from @a number, with separated groups of 3 digits
The separator is as normal for the current locale, or ',' if it has none
@param number the number to be processed

@return newly-allocated UTF-8 string
*/
gchar *e2_utils_get_number_string (guint64 number)
{
	gchar digits[24];
	const gchar *s = nl_langinfo (THOUSEP);
	//this may be a multi-byte string, e.g. a narrow space
	gchar *separator = (s == NULL || *s == '\0') ? g_strdup (",") : e2_utf8_from_locale (s);
	gint i, len = g_snprintf (digits, sizeof (digits), "%" G_GUINT64_FORMAT, number);
	GString *grouped = g_string_sized_new (2 * sizeof (digits));
	for (i = 0; i < len; i++)
	{
		if (i > 0 && (len - i) % 3 == 0)
			g_string_append (grouped, separator);
		g_string_append_c (grouped, digits[i]);
	}
	g_free (separator);
	return g_string_free (grouped, FALSE);
}

/**
@brief convert from a character-offset to a byte-offset within @a utf8_string
@param utf8_string the string in which we want the offset
@param charoffset 0-based character-position in @a utf8_string, may be < 0 to indicate position relative to end
@return the byte-offset, or -1 upon error
*/
gint e2_utils_get_byte_position (const gchar *utf8_string, gint charoffset)
{
	if (charoffset == 0)
		return 0;
	//glib doesn't do any bounds check, so we do that here
	gint len = g_utf8_strlen (utf8_string, -1);
	if (charoffset > 0)
	{
		if (charoffset >= len)
			return -1;
	}
	else
#ifdef USE_GLIB2_10
	{
		if (-charoffset >= len)
			return -1;
	}
#else
		return -1;
#endif

	const gchar *s = g_utf8_offset_to_pointer (utf8_string, charoffset);
	return (s - utf8_string);
}

/**
@brief if necessary, replace "non-UNIX" line-separators in @a text with LF
In-place conversion is performed. If there are different separators, nothing is
converted, because that can't be reverted.
@param text 0-terminated string to be processed
@return value indicating the type of separator to be restored, CR or LF or CR+LF
*/
gint e2_utils_LF_line_ends (gchar *text)
{
	gchar *s, *d;
	gboolean lf = FALSE, cr = FALSE, crlf = FALSE;
	for (s = text; *s != '\0'; s++)
	{
		if (*s == LF)
			lf = TRUE;
		else if (*s == CR)
		{
			if (*(s + 1) == LF)
			{
				crlf = TRUE;
				s++;
			}
			else
				cr = TRUE;
		}
	}
	if (lf || cr == crlf)
		return LF;	//also the default if we find no break

	for (s = d = text; *s != '\0'; s++, d++)
	{
		if (*s == CR)
		{
			*d = LF;
			if (crlf)
				s++;
		}
		else
			*d = *s;
	}
	*d = '\0';
	return (crlf) ? CR + LF : CR;
}
/**
@brief Convert LF line-separators in @a text to @a separator
@param text string to be processed, must be freeable
@param separator desired line-break = CR or LF or CR+LF
@return pointer to adjusted text, maybe different from the original
*/
gchar *e2_utils_revert_line_ends (gchar *text, gint separator)
{
	gchar *s;
	if (separator == CR)
	{
		for (s = text; *s != '\0'; s++)
		{
			if (*s == LF)
				*s = CR;
		}
	}
	else if (separator == CR+LF)
	{
		gsize count = 0;
		for (s = text; *s != '\0'; s++)
		{
			if (*s == LF)
				count++;
		}
		gchar *newtext = g_malloc (s - text + count + 1);
		gchar *d = newtext;
		for (s = text; *s != '\0'; s++)
		{
			//added text may contain CR+LF already
			if (*s == LF && (s == text || *(s - 1) != CR))
				*d++ = CR;
			*d++ = *s;
		}
		*d = '\0';
		g_free (text);
		text = newtext;
	}
	return text;
}
#ifdef E2_MAGIC
/**
@brief establish non-persistent interface to libmagic
@param iface pointer to iface struct to be populated

@return TRUE if connenction is all ok
*/
gboolean e2_utils_fill_magic_iface (MagicIface *iface)
{
	iface->libhandle = dlopen (MAGIC_LIB_NAME, RTLD_LAZY | RTLD_LOCAL
#ifdef RTLD_DEEPBIND
	| RTLD_DEEPBIND
#endif
	);
	if (iface->libhandle != NULL)
	{
		iface->open = dlsym (iface->libhandle, "magic_open");
		iface->close = dlsym (iface->libhandle, "magic_close");
		iface->setflags = dlsym (iface->libhandle, "magic_setflags");
		iface->load = dlsym (iface->libhandle, "magic_load");
		iface->file = dlsym (iface->libhandle, "magic_file");
		iface->error = dlsym (iface->libhandle, "magic_error");
		return TRUE;
	}
	return FALSE;
}
#endif
/**
@brief get mimetype of @a localpath
This is intended only for occasional, non-time-critical usage
Symlinks will not be traversed
@param localpath pointer to item data, including localised path string

@return newly-allocated string (presumably ASCII) or NULL
*/
gchar *e2_utils_get_mimetype (VPATH *localpath)
{
	gchar *mime = NULL;
#ifdef E2_VFS
	if (e2_fs_item_is_mounted (localpath))
	{
#endif
		gchar *command;
		gchar *qp = g_shell_quote (VPCSTR (localpath));
		command = e2_utils_strcat ("xdg-mime query filetype ", qp);
		if (e2_fs_get_command_output (command, (gpointer *) &mime))
		{
			g_strstrip (mime); //strip trailing \n and any whitespace
			if (*mime == '\0')
			{
				g_free (mime);
				mime = NULL;
			}
		}
		if (mime == NULL)
		{
			//xdg command failed, maybe due to no xdg utilities, or unrecognised type
#ifdef E2_MAGIC
			MagicIface ifc;

			if (e2_utils_fill_magic_iface (&ifc))
			{
				magic_t handle = ifc.open (
					MAGIC_PRESERVE_ATIME | MAGIC_RAW | MAGIC_ERROR | MAGIC_DEVICES | MAGIC_MIME_TYPE);
				if (handle != NULL)
				{
					ifc.load (handle, NULL); //load failure will result in NULL msg
					const gchar *msg = ifc.file (handle, VPCSTR (localpath));
					if (msg != NULL)
					{
						mime = g_strdup (msg);
						g_strstrip (mime);	//get rid of \n etc
						if (*mime == '\0')
						{
							g_free (mime);
							mime = NULL;
						}
					}
					else
					{
						//X - ifc.error (handle);
						printd (DEBUG, "no libmagic advice for %s", VPSTR (localpath));
					}
					ifc.close (handle);
				}
				else
				{
					printd (WARN, "no libmagic connection");
				}
				dlclose (ifc.libhandle);
			}
			else
			{
				printd (WARN, "no libmagic found");
			}
#else
			g_free (command);
			command = e2_utils_strcat ("file -bhprs --mime-type ", qp);
			if (e2_fs_get_command_output (command, (gpointer *) &mime))
			{
				g_strstrip (mime); //strip trailing \n and any whitespace
				if (*mime == '\0')
				{
					g_free (mime);
					mime = NULL;
				}
			}
#endif
		}
		g_free (qp);
		g_free (command);
#ifdef E2_VFS
	}
	else
	{
# ifdef E2_VFSTMP
		//FIXME get mime for GFile
# else
		mime = g_strdup ("unknown");
# endif
	}
#endif
	return mime;
}
/**
@brief get name of current locale's default character encoding, with fallback

@param encoding store for pointer to name string
@return
*/
void e2_utils_get_charset (const gchar **encoding)
{
	g_get_charset (encoding);
	if (*encoding == NULL)
	//might as well use fs fallback encoding as any other !
		*encoding = e2_cl_options.fallback_encoding;
}
/**
@brief convert utf8 string @a string to lower case

@param string utf-8 string to be processed
@return newly allocated lc string: must be freed
*/
gchar *e2_utils_str_to_lower (gchar *string)
{
	return g_utf8_strdown (string, -1);
}
/**
@brief append @a string to the full path of the dir shown in @a view

@param view pointer to view data struct
@param string the string which will be appended, localised or utf-8, in accord with @a localised
@param localise TRUE to localise dir path before joining

@return newly allocated joined localised or utf8 string, or NULL on error
*/
gchar *e2_utils_dircat (ViewInfo *view, const gchar *string, gboolean localise)
{
	gchar *dir, *joined;
	dir = (localise) ? D_FILENAME_TO_LOCALE (view->dir) : view->dir;
	joined = e2_utils_strcat (dir, string);
	if (localise)
		g_free (dir);
	return joined;
}
/**
@brief join strings @a string1 and @a string2

This is for localised strings, for which g_strconcat() (maybe?) shouldn't be used
TODO allocation-error message needs BGL closed

@param string1 the string which will start the returned string, or NULL 
@param string2 the string which will be appended, or NULL
@return newly allocated joined string, or NULL upon error
*/
gchar *e2_utils_strcat (const gchar *string1, const gchar *string2)
{
	gint len1 = (string1 != NULL) ? strlen (string1) : 0;
	gint len2 = (string2 != NULL) ? strlen (string2) + sizeof (gchar) : sizeof (gchar);//include the trailing 0 
	gchar *result = g_try_malloc (len1 + len2);
	CHECKALLOCATEDWARN (result, return NULL;); //TODO assumes BGL closed
	if (result != NULL)
	{
		if (len1 > 0)
			memcpy (result, string1, len1);
		if (string2 != NULL)
			memcpy (result + len1, string2, len2);
		else
			result[len1] = '\0';
	}
	return result;
}
/**
@brief Like strsplit() but retains the delimiter as part of the string

@param string string to be split
@param delimiter separator string
@param max_tokens maximum number of separated parts, or -1 for no limit
@return NULL-terminated array of strings, or NULL if error occurred
*/
gchar **e2_utils_str_breakup (const gchar *string, const gchar *delimiter,
	gint max_tokens)
{
	GSList *string_list = NULL, *slist;
	gchar *s, *casefold, *new_string;
	gchar **str_array;
	guint i, n = 1;

	g_return_val_if_fail (string != NULL, NULL);
	g_return_val_if_fail (delimiter != NULL, NULL);

	if (max_tokens < 1)
		max_tokens = G_MAXINT;

	s = strstr (string, delimiter);
	if (s != NULL)
	{
		guint delimiter_len = strlen (delimiter);

		do
		{
			guint len = s - string + delimiter_len;
			new_string = NEW (gchar, len + 1);
			if (new_string == NULL && string_list != NULL)
			{
				g_slist_foreach (string_list, (GFunc) g_free, NULL);
				g_slist_free (string_list);
			}
			g_return_val_if_fail (new_string != NULL, NULL);
			g_strlcpy (new_string, string, len);
			new_string[len] = 0;
			casefold = g_utf8_casefold (new_string, -1);
			g_free (new_string);
			new_string = g_utf8_normalize (casefold, -1, G_NORMALIZE_ALL);
			g_free (casefold);
			string_list = g_slist_prepend (string_list, new_string);
			n++;
			string = s + delimiter_len;
			s = strstr (string, delimiter);
		} while (--max_tokens && s);
	}

	if (*string)
	{
		n++;
		casefold = g_utf8_casefold (string, -1);
		new_string = g_utf8_normalize (casefold, -1, G_NORMALIZE_ALL);
		g_free (casefold);
		string_list = g_slist_prepend (string_list, new_string);
	}

	str_array = NEW (gchar*, n);
	if (str_array == NULL && string_list != NULL)
	{
		g_slist_foreach (string_list, (GFunc) g_free, NULL);
		g_slist_free (string_list);
	}
	g_return_val_if_fail (str_array != NULL, NULL);

	i = n - 1;

	str_array[i--] = NULL;
	for (slist = string_list; slist; slist = slist->next)
		str_array[i--] = slist->data;

	g_slist_free (string_list);

	return str_array;
}
/**
@brief find the first (if any) "normal" occurrence of 1-byte char @a c in @a string
In this context, a normal occurrence is (sort-of) outside quotes, and not escaped.
Intended for finding whitespace or punctuation, and so uses ascii scanning
@param string the string which is to be examined
@param c the character to scan for
@return pointer to the found char, or NULL if not found
*/
gchar *e2_utils_bare_strchr (gchar *string, gchar c)
{
	gchar quote = '\0';
	gboolean ansi = FALSE;
	for (gchar *p = string; *p != '\0'; p++)
	{
		if (*p == '\\' && (quote != '\'' || ansi) && p[1] != '\0')
			p++;
		else if (quote != '\0')
		{
			if (*p == quote) { quote = '\0'; ansi = FALSE; }
		}
		else if (*p == '$' && p[1] == '\'')
		{
			quote = '\'';
			ansi = TRUE;
			p++;
		}
		else if (*p == '\'' || *p == '"')
			quote = *p;
		else if (*p == c)
			return p;
	}
	return NULL;
}
/**
@brief find the first (if any) space or tab from the start of @a string
This uses ascii scanning
@param string the string which is to be processed
@return pointer to the whitespace char, or NULL if not found
*/
gchar *e2_utils_find_whitespace (gchar *string)
{
	register gchar c;
	gchar *s = string;
	while ((c = *s) != '\0')
	{
		if (c == ' ' || c == '\t')
			return s;
		s++;
	}
	return NULL;
}
/**
@brief find the first (if any) non-space-or-tab from the start of @a string
This uses ascii scanning
@param string the string which is to be processed
@return pointer to the non-whitespace char, or NULL if not found
*/
gchar *e2_utils_pass_whitespace (gchar *string)
{
	register gchar c;
	gchar *s = string;
	while ((c = *s) != '\0')
	{
		if (!(c == ' ' || c == '\t'))
			return s;
		s++;
	}
	return NULL;
}
//tag E2_BADQUOTES
/**
@brief get a copy of @a string with surrounding double quotes if not already quoted
If @a string is empty, no quotes are added. Existing quotes may be '' or "".
Any embedded and unescaped char matching the quotes will be escaped
@param string the string which is to be processed

@return newly-allocated string
*/
gchar *e2_utils_quote_string (const gchar *string)
{
	gboolean quoted;
	gchar c;
	gchar *p, *q;
	gchar escaped[3] = { '\\',0,0 };
	gchar *unescaped = escaped + sizeof(gchar);

	c = *string;
	if (c == '"') //single-quoted string works only if double-quotes added
	{
		q = (gchar *) string + strlen (string) - sizeof (gchar);
		quoted = (*q == c);
		if (quoted) //already quoted
		{
			*unescaped = c;	//setup fake strings
			//prevent double-escaping
			//don't ignore existing quotes for cleanup, that stuffs a filename that's actually quoted
			p = e2_utils_str_replace (string, "\\", "\\\\");
			q = e2_utils_str_replace (p, unescaped, escaped);
			g_free (p);
			p = g_strconcat (unescaped, q, unescaped, NULL);
			g_free (q);
		}
	}
	else if (G_LIKELY (c != '\0'))
		quoted = FALSE;
	else	//string is empty
	{
		quoted = TRUE;
		p = g_strdup (string);
	}

	if (!quoted)	//add double-quotes
	{
		*unescaped = '"';
		p = e2_utils_str_replace (string, "\\", "\\\\");
		q = e2_utils_str_replace (p, unescaped, escaped);
		g_free (p);
		p = g_strconcat (unescaped, q, unescaped, NULL);
		g_free (q);
	}
	return p;
}
/**
@brief get a copy of @a string without quotes
Leading and/or trailing whitespace is ignored. Quote chars (if any) may be ' or ".
If quotes are removed, any corresponding escaped quote-char inside @a string is
unescaped
@param string the string which is to be processed

@return newly-allocated string, or NULL if @a string is empty or only whitespace
*/
gchar *e2_utils_unquote_string (const gchar *string)
{
	gboolean quoted;
	gchar c1;
	gchar *p;

	p = e2_utils_pass_whitespace ((gchar *)string);
	if (p == NULL)
		return NULL;
	c1 = *p;
	quoted = (c1 == '"' || c1 == '\'');
	if (quoted)
	{
		gchar c2;
		gchar *q = p + strlen (p) - sizeof (gchar);
getlast:
		c2 = *q;
		if (c1 == c2 && q > p)	//a quote-char alone doesn't quote anything
		{
			gchar escaped[3] = { '\\',c1,0 };
			gchar *unescaped = escaped + sizeof(gchar);
			p++;
			p = g_strndup (p, q - p);
			q = e2_utils_str_replace (p, "\\\\", "\\");
			g_free (p);
			p = e2_utils_str_replace (q, escaped, unescaped);
			g_free (q);
		}
		else if (c2 == ' ' || c2 == '\t')
		{
			q--;	//doesn't matter if now at backend of UTF-8 char
			if (q > p)
				goto getlast;
			else
				p = g_strdup (p);
		}
		else
			p = g_strdup (p);
	}
	else
		p = g_strdup (p);

	return p;
}
/**
@brief find the first (if any) space-separated substring in @a string
Leading whitespace in @a string is ignored.
Embedded escaped chars (esp. " or ') may be present in the returned string,
whether or not that's quoted.
@param string the string which is to be processed
@param quoted TRUE to return the substring with surrounding "" or '', "" added if necessary
@return newly-allocated string, or NULL if no substring found
*/
gchar *e2_utils_get_first_part (gchar *string, gboolean quoted)
{
	gchar *s1, *s2;
	gboolean quotednow;
	gchar c, n;
	gchar q[2] = { 0,0 };	//fake string

	s1 = e2_utils_pass_whitespace (string);
	if (s1 == NULL)
		return NULL;
	c = *s1;
	quotednow = (c == '"' || c == '\'');
	if (quoted)
	{
		if (quotednow)
		{
			s2 = ++s1;
			while ((s2 = strchr (s2, c)) != NULL)
			{
				if (G_LIKELY (s2 > s1))
				{
					if (*(s2 - sizeof (gchar)) != '\\'	//not escaped
						|| s2 == s1 + sizeof (gchar)	//2 adjacent quotes at start
						|| *(s2 - 2 * sizeof (gchar)) == '\\' //double-escaped == not really
					   )
					{
						n = *(++s2);
						if (n == ' ' || n == '\t' || n == '\0')
							break;
					}
					else
						s2++;
				}
				else	//found at start
				{
					n = *(++s2);
					if (n == ' ' || n == '\t' || n == '\0')
						break;
				}
			}
			s1--;
			q[0] = c;
			s2 = (s2 != NULL) ?
				g_strndup (s1, s2 - s1):	//include the found " or '
				e2_utils_strcat (s1, q);
//tag E2_BADQUOTES
			s1 = e2_utils_quote_string (s2);
			g_free (s2);
		}
		else	//add quotes
		{
			s2 = e2_utils_find_whitespace (s1);
			if (s2 != NULL)
			{
				c = *s2;
				*s2 = '\0';
			}
			else
				c = 0;	//warning prevention
			//quote part- or whole-string CHECKME ok to escape embedded "
			s1 = e2_utils_quote_string (s1);
			if (s2 != NULL)
				*s2 = c;
		}
	}
	else	//want substring without quotes
	{
		if (quotednow)
		{	//strip quotes
			s1++;
			s2 = s1;
			while ((s2 = strchr (s2, c)) != NULL)
			{
				if (G_LIKELY (s2 > s1))
				{
					if (*(s2 - sizeof (gchar)) != '\\'	//not escaped
						|| s2 == s1 + sizeof (gchar)	//2 adjacent quotes at start
						|| *(s2 - 2 * sizeof (gchar)) == '\\' //double-escaped == not really
					   )
					{
						n = *(++s2);
						if (n == ' ' || n == '\t' || n == '\0')
						{
							s2--; //back to the quote
							break;
						}
					}
					else
						s2++;
				}
				else	//found at start
				{
					n = *(++s2);
					if (n == ' ' || n == '\t' || n == '\0')
					{
						s2--; //back to the quote
						break;
					}
				}
			}
			gchar escaped[3] = { '\\',c,0 };
			gchar *unescaped = escaped + sizeof(gchar);
			if (s2 != NULL)
			{	//unescape quoted substring
				s1 = g_strndup (s1, s2 - s1);
				s2 = e2_utils_str_replace (s1, "\\\\", "\\");
				g_free (s1);
			}
			else	//no closing quote
			{
				s2 = e2_utils_str_replace (s1, "\\\\", "\\");
			}
			s1 = e2_utils_str_replace (s2, escaped, unescaped);
			g_free (s2);
		}
		else
		{	//get part without quotes
			s2 = e2_utils_find_whitespace (s1);
			s1 = (s2 != NULL) ? g_strndup (s1, s2 - s1) : g_strdup (s1);
		}
	}
	return s1;
}
/*gchar *get_key_name (gint keyval)
{
	return gdk_keyval_name (gdk_keyval_to_lower (keyval));
} */
static gchar *_e2_utils_expand_macros (const gchar *text, const gchar *for_each,
	gboolean command);

static gchar *prefix = NULL;
static gulong savecount = 0;	//so initial used value defaults to 1

/**
@brief Replace macro(s) in string @a text with appropriate value(s)

Supported macro codes are %c, [%]%d, [%]%D, [%]%e, [%]%E, [%]%f, [%]%F,
[%]%p, [%]%P(= F), [%]%o, [%]%O, %t, %{...} %$...$. Also *
These 'letters' are hard-coded CHECKME should the letters be translatable, non-ascii ?
(%c macro is also processed in rename plugin, so that counter(s) can be recorded
for incrementation purposes)
Expects BGL on/closed
@param text UTF-8 (or ascii) string, possibly with macros to be expanded
@param for_each UTF-8 string with name(s) or path(s) of item(s) to substitute for any "%e" "%f" or "%p", or NULL to use selected items

@return newly allocated string, or NULL if failure, or 0x1 if prompt macro cancelled
*/
gchar *e2_utils_expand_macros (const gchar *text, const gchar *for_each)
{
	return _e2_utils_expand_macros (text, for_each, FALSE);
}
/**
@brief Replace macro(s) in a command which will be run
This is the same as e2_utils_expand_macros(), except for the quoting of names,
which protects everything in them from the further processing of the command.
@param text UTF-8 command
@param for_each UTF-8 string with name(s) or path(s) of item(s), or NULL to use selected items

@return newly allocated string, or NULL if failure, or 0x1 if prompt macro cancelled
*/
gchar *e2_utils_expand_command_macros (const gchar *text, const gchar *for_each)
{
	return _e2_utils_expand_macros (text, for_each, TRUE);
}
/**
@brief append quoted @a name to @a text, for macro expansion

@param text the string to which the name is added
@param name UTF-8 name
@param command TRUE if @a text is a command which will be run

@return
*/
static void _e2_utils_append_quoted (GString *text, const gchar *name, gboolean command)
{
	gchar *qp = (command) ?
		e2_command_quote_name (name, e2_command_open_quote (text->str)) :
		e2_utils_quote_string (name);
	g_string_append (text, qp);
	g_free (qp);
}
static gchar *_e2_utils_expand_macros (const gchar *text, const gchar *for_each,
	gboolean command)
{
	GString *command_string = g_string_new ("");
	gchar *s, *free_this, *command_copy, *utf;

#ifdef E2_REFRESH_DEBUG
	printd (DEBUG, "disable refresh, expand macros");
#endif
	command_copy = g_strdup (text);
	free_this = s = command_copy;
	while ((s = strchr (command_copy, '%')) != NULL)	//if always ascii %, don't need g_utf8_strchr()
	{
		*s = '\0';
		s++;
		g_string_append (command_string, command_copy);
		gboolean with_quotes = TRUE;
		command_copy = s + sizeof (gchar); //CHECKME just s?
		if (*s == '%')
		{
			s++;
			command_copy++;
			with_quotes = FALSE;
		}
		if (*s == '\0')
		{	//the text ends with '%' or '%%'
			g_string_append_c (command_string, '%');
			command_copy = s;
			break;
		}
		switch (*s)
		{
#ifdef E2_BADQUOTES
			case 'e':
#endif
			case 'f':
			case 'p':
			{
#ifdef E2_BADQUOTES
				gchar *qp;
#endif
				if (for_each != NULL)	//use specified item name
				{
					gchar *name, *p;
					//the supplied name may or may not have a path
					name = g_path_get_basename (for_each);
					if (!strcmp (name, for_each)) //no path in for_each
						p = (*s == 'p') ?
							e2_utils_dircat (curr_view, for_each, FALSE) : (gchar *)for_each;
					else //path in for_each
						p = (*s == 'p') ? (gchar *)for_each : name;
					if (with_quotes)	//use existing "" or '' or added ""
						_e2_utils_append_quoted (command_string, p, command);
					else
					{
#ifdef E2_BADQUOTES
						if (*s == 'e')	//escape only
						{
							qp = e2_utils_quote_string (p);
							gchar *e = qp + strlen (qp) - sizeof (gchar);
							*e = '\0';
							command_string = g_string_append (command_string, qp + sizeof (gchar));
							g_free (qp);
						}
						else
#endif
							command_string = g_string_append (command_string, p);
					}

					g_free (name);
					if (p != for_each && p != name)
						g_free (p);
				}
				else	//use selected items
				{
					e2_filestore_disable_one_refresh (PANEACTIVE);  //prevent any change to the selected items ?
					GList *sel = e2_fileview_get_selected_local (curr_view, TRUE);
#ifdef E2_REFRESH_DEBUG
					printd (DEBUG, "enable refresh, expand macros 1");
#endif
					if (sel == NULL)
					{
						e2_filestore_enable_one_refresh (PANEACTIVE);
						e2_output_print_error (_("No item selected"), FALSE);
						//CHECKME continue parsing instead of aborting
						g_free (free_this);
						g_string_free (command_string, TRUE);
						return NULL;
					}
					else
					{
						GList *member;
						for (member = sel; member != NULL; member = member->next)
						{
							//refresh disabled, no need for D_FILENAME_FROM_LOCALE ?
							utf = F_FILENAME_FROM_LOCALE (((FileInfo *)member->data)->filename);
							gchar *replace = (*s == 'p') ?
								e2_utils_strcat (curr_view->dir, utf):
								g_strdup (utf);
							if (prefix != NULL)
							{
								gchar *freeme = replace;
								replace = e2_utils_strcat (prefix, replace);
								g_free (freeme);
							}
							if (with_quotes)
								_e2_utils_append_quoted (command_string, replace, command);
							else
							{
#ifdef E2_BADQUOTES
								if (*s == 'e')	//escape only
								{
									qp = e2_utils_quote_string (replace);
									gchar *e = qp + strlen (qp) - sizeof (gchar);
									*e = '\0';
									command_string = g_string_append (command_string, qp + sizeof (gchar));
									g_free (qp);
								}
								else
#endif
									command_string = g_string_append (command_string, replace);
							}

							g_free (replace);

							if (member->next != NULL)
								command_string = g_string_append_c (command_string, ' ');
							F_FREE (utf, ((FileInfo *)member->data)->filename);
						}
						g_list_free (sel);
						e2_filestore_enable_one_refresh (PANEACTIVE);
					}
				}
			}
			break;
#ifdef E2_BADQUOTES
			case 'E':
#endif
			case 'F':
			case 'P':
			{
				e2_filestore_disable_one_refresh (PANEINACTIVE);
				GList *sel = e2_fileview_get_selected_local (other_view, TRUE);
#ifdef E2_REFRESH_DEBUG
				printd (DEBUG, "enable refresh, expand macros 2");
#endif
				if (sel == NULL)
				{
					e2_filestore_enable_one_refresh (PANEINACTIVE);
					e2_output_print_error (_("No item selected in other pane"), FALSE);
					//FIXME continue parsing instead of aborting
					g_free (free_this);
					g_string_free (command_string, TRUE);
					return NULL;
				}
				else
				{
					GList *member;
					for (member = sel; member != NULL; member = member->next)
					{
						//refresh disabled, no need for D_FILENAME_FROM_LOCALE
						utf = F_FILENAME_FROM_LOCALE (((FileInfo *)member->data)->filename);
						gchar *replace = (*s == 'P') ?
							e2_utils_strcat (other_view->dir, utf):
							g_strdup (utf);
						if (prefix != NULL)
						{
							gchar *freeme = replace;
							replace = e2_utils_strcat (prefix, replace);
							g_free (freeme);
						}
						if (with_quotes)
							_e2_utils_append_quoted (command_string, replace, command);
						else
						{
#ifdef E2_BADQUOTES
							if (*s == 'E')	//escape only
							{
								gchar *qp = e2_utils_quote_string (replace);
								gchar *e = qp + strlen (qp) - sizeof (gchar);
								*e = '\0';
								command_string = g_string_append (command_string, qp + sizeof (gchar));
								g_free (qp);
							}
							else
#endif
								command_string = g_string_append (command_string, replace);
						}

						if (member->next != NULL)
							command_string = g_string_append_c (command_string, ' ');
						g_free (replace);
						F_FREE (utf, ((FileInfo *)member->data)->filename);
					}
					g_list_free (sel);
					e2_filestore_enable_one_refresh (PANEINACTIVE);
				}
			}
			break;
			case 'd':
			case 'D':
			{
				gchar *s1, *s2;
				s1 = (*s == 'd') ? curr_view->dir : other_view->dir;
				s1 = g_strdup (s1);
				s2 = s1 + strlen (s1) - sizeof(gchar);
				if (s2 > s1 && *s2 == G_DIR_SEPARATOR)
					*s2 = '\0';
				//no auto shell-style quoting/escaping for dir path as the user
				//can manually quote a %d or %D
				if (with_quotes)
					_e2_utils_append_quoted (command_string, s1, command);
				else
					g_string_append (command_string, s1);
				g_free (s1);
			}
				break;
			case 'o':
			case 'O':
			{
				gchar *s1;
				s1 = e2_output_get_active_text (*s == 'O');
				if (s1 != NULL && *s1 != '\0')
				{
					if (with_quotes)
						_e2_utils_append_quoted (command_string, s1, command);
					else
					{
						gchar *s2 = e2_utils_unquote_string (s1);
						if (s2 != NULL)	//not only whitespace
							command_string = g_string_append (command_string, s2);
						g_free (s2);
					}
				}
				g_free (s1);
			}
				break;
			case 'c':
			{
				gchar numfmt[20];
				gulong count, width;
				//parse count and width
				s++;
				count = strtoul (s, &command_copy, 10);
				if (command_copy == s)	//no number provided
					count = ++savecount;	//use stored value
				else
				{
					savecount = count;
					s = command_copy;
				}
				if (*s == ',')	//no whitespace check
				{
					s++;
					width  = strtoul (s, &command_copy, 10);
					if  (command_copy == s)
						width = 1;	//no number provided
					else
						s = command_copy;
				}
				else
					width = 1;
				numfmt[0] = '%';
				//create count string using value and width
				if (width > 1)
					g_snprintf (numfmt+1, sizeof(numfmt)-1, "0%ulu", (guint) width);
				else
					g_strlcpy (numfmt+1, "lu", sizeof(numfmt)-1);
				g_string_append_printf (command_string, numfmt, count);

				command_copy = s;
			}
				break;
			case 't':
			{
				gchar *tmp = e2_utils_get_temp_path (NULL);
				g_string_append (command_string, tmp);	//no quoting
				g_free (tmp);
			}
				break;
			case '!':
			case 'h':
			{
				gchar *s1, *s2, *beginswith = NULL;
				gboolean wordfind, ignore;
				glong back, firstword = 0, lastword = 0;
				s1 = s + sizeof (gchar);
				s2 = NULL;
				//how far back in the history maybe specified
				back = strtol (s1, &s2, 10);
				if (back == 0) //no conversion or entered 0
					back = 1;
				else if (back < 0) //-n is allowed
					back = -back;
				if (s2 > s1)
					s1 = s2;
				wordfind = ignore = FALSE;
reswitch:
				switch (*s1)
				{
					case ' ':
					case '\t':
					case '\n':
					case '\r':
					case '(':
						ignore = TRUE;
						break; //un-recognised sequence
					case '!':
						back = 1;
						s1++;
						goto reswitch;
					case ':':
						wordfind = TRUE;
						s1++;
						goto reswitch;
					case '^':
						firstword = 1;
						lastword = 1;
						s2 = s1 + sizeof (gchar);
						break;
					case '$':
						firstword = -1;
						lastword = -1;
						s2 = s1 + sizeof (gchar);
						break;
					case '*':
						firstword = 1;
						lastword = -1;
						s2 = s1 + sizeof (gchar);
						break;
					case '-':
						if (wordfind)
						{
							firstword = 0;
							s1++;
							if (*(s1) == '$')
							{
								lastword = -1;
								s2 = s1 + sizeof (gchar);
								break;
							}
							else
							{
								lastword = strtol (s1, &s2, 10);
								if (s2 > s1 && lastword >= 0) //conversion done
									break;

								ignore = TRUE;
							}
						}
						//cleanup and abort
//						e2_output_print_error (_("Invalid command-history-macro"), FALSE);
//						g_string_free (command_string, TRUE);
//						return NULL;
						break;
					default:
						if (wordfind)
						{
							//check for [n][][-[][m]]
							firstword = strtol (s1, &s2, 10);
							if (s2 > s1)
							{
								if (firstword < 0)
								{
									lastword = -firstword;
									firstword = 0;
								}
								else //a +ve number found, for first word
								{
									s1 = s2;
									lastword = strtol (s1, &s2, 10);
									if (s2 > s1)
									{
										if (lastword < 0)
											lastword = -lastword;
										else
										{
											//handle []-[]$
											s2 = e2_utils_pass_whitespace (s1);
											if (s2 != NULL && *s2 == '-')
											{
												s2++;
												if (*s2 == '$')
												{
													lastword = -1;
													s2++;
												}
												else
												{
													//FIXME
													ignore = TRUE;
												}
											}
										}
									}
									else //no conversion for a second number
									{
										//handle []-[]$
										s2 = e2_utils_pass_whitespace (s1);
										if (s2 != NULL && *s2 == '-')
										{
											s2++;
											if (*s2 == '$')
											{
												lastword = -1;
												s2++;
											}
											else
											{
												//FIXME
												ignore = TRUE;
											}
										}
										else //nothing found, so just a single number
										{
											lastword = firstword;
											s2 = s1;
										}
									}
								}
							}
						}
						else //assume searched command is wanted
							if ((s2 = e2_utils_bare_strchr (s1, ':')) != NULL)
						{
							beginswith = g_strndup (s1, s2-s1);
							s1 = s2 + sizeof (gchar);
							wordfind = TRUE;
							firstword = 0; //default to minimal (safe) part of prior command
							lastword = 0;
							goto reswitch;
						}
						else //use some or all of this command as search string
						{
							s2 = e2_utils_bare_strchr (s1, ' ');
							beginswith = (s2 != NULL) ?
								g_strndup (s1, s2-s1) : g_strdup (s1);
							firstword = 0;
							lastword = 0;
							if (s2 == NULL)
								s2 = s1 + strlen (s1); //to end of the used string
						}
						break;
				}

				if (ignore)
				{
					g_free (beginswith);
					break;
				}

				//get the command and its wanted part(s)
				const gchar *priorcmd = e2_task_find_prior_command (back, beginswith);
				g_free (beginswith);

				if (priorcmd != NULL)
				{
					GString *history = g_string_new ("");
					const gchar *p = priorcmd;
					glong indx = 0;

					if (firstword >= 0 && lastword >= 0 && lastword < firstword)
					{
						glong tmp = firstword;
						firstword = lastword;
						lastword = tmp;
					}

					while (*p != '\0')
					{
						if (firstword == -1)
							history = g_string_truncate (history, 0); //ignore previous words

						gchar *sep = e2_utils_bare_strchr ((gchar *)p, ' ');
						if (sep != NULL)
						{
							if (++indx > firstword)
							{
								//append this word
								gchar *thisword = g_strndup (p, sep - p);
								history = g_string_append_c (history, ' ');
								history = g_string_append (history, thisword);
								g_free (thisword);
							}
							if (indx > lastword && lastword != -1)
								break;
							p = e2_utils_pass_whitespace (sep);
							if (p == NULL)
								break;
						}
						else
						{
							//handle last word
							if (++indx > firstword)
							{
								history = g_string_append_c (history, ' ');
								history = g_string_append (history, p);
							}
							break;
						}
					}

					if (indx == lastword + 1 || lastword == -1)
					{
						//good
						if (history->len > 0)	//there are enough words
							command_string = g_string_append (command_string,
								history->str + sizeof (gchar)); //omit leading ' '
						command_copy = s2;
					}
					else
					{
						//FIXME
//						e2_output_print_error (_("No matching command-history item"), FALSE);
//						g_string_free (history, TRUE);
//						g_string_free (command_string, TRUE);
//						return NULL;
					}
					g_string_free (history, TRUE);
				}
				else //no suitable history item
				{
					//FIXME
//					e2_output_print_error (_("No matching command-history item"), FALSE);
//					g_string_free (command_string, TRUE);
//					return NULL;
				}
			}
				break;
			case '{':
				if ((s = strchr (command_copy, '}')) == NULL)	//always ascii }, don't need g_utf8_strchr()
				{
					e2_output_print_error (_("No matching '}' found in action text"), FALSE);
					g_free (free_this);
					g_string_free (command_string, TRUE);
					return NULL;
				}
				else
				{
					*s = '\0';	//end of bracketed text
					gchar *user_input, *cend, *sep, *cleaned;
					DialogButtons result;
//tag PASSWORDINPUT gboolean hidden = FALSE;
					gboolean has_history = FALSE;
					GList *thishistory = NULL;
					sep = command_copy;
					//FIXME a better syntax (but | separator makes command look like a pipe)
					while ((sep = strchr (sep, '@')) != NULL)
					{
						if (*(sep-1) == '\\' || *(sep+1) == '@' || *(sep-1) == '@')
							sep++;
						else
							break;
					}
					if (sep != NULL)
					{
						while (command_copy < sep)
						{
							if (*command_copy == '(')
							{
								command_copy++;
								*sep = '\0';
								if ((cend = strchr (command_copy, ')')) != NULL)
								{
									*cend = '\0';
									has_history = TRUE;
									break;
								}
							}
/*tag PASSWORDINPUT
							else if (*command_copy == '*')
							{
								hidden = TRUE;
								break;
							}
*/							command_copy++;	//keep looking
						}
					}
					if (//!hidden &&
						!has_history)
						cleaned = e2_utils_str_replace (command_copy, "\\@", "@");
					else
						cleaned = e2_utils_str_replace (sep+1, "\\@", "@");
					gchar *prompt = e2_utils_get_markup (cleaned);
					g_free (cleaned);
/*tag PASSWORDINPUT
					if (hidden)
						result = e2_dialog_password_input (NULL, prompt, &user_input);

					else
*/						if (has_history)
					{
						e2_cache_list_register (command_copy, &thishistory);
						result = e2_dialog_combo_input (NULL, prompt, NULL, 0,
							&thishistory, &user_input);
						e2_cache_unregister (command_copy);	//backup the history list
						e2_list_free_with_data (&thishistory);
					}
					else	//default
						result = e2_dialog_line_input (NULL, prompt, "", 0,
							FALSE, &user_input);
					g_free (prompt);

					command_copy = s+1;
					if (result == OK)
					{	//a blank entry will not return OK
						//re-enter to expand %f etc in input
						gchar *expinput = _e2_utils_expand_macros (user_input, for_each, command);
						g_free (user_input);
						if (expinput <= (gchar *)1)
						{	//without that input, the command would do something else
							g_free (free_this);
							g_string_free (command_string, TRUE);
							return expinput;
						}
						g_string_append (command_string, expinput);
						g_free (expinput);
					}
					else
					{
						g_free (free_this);
						g_string_free (command_string, TRUE);
						return GINT_TO_POINTER (1);	//1 is cancel signal
					}
				}
				break;
			case '$':
				if ((s = strchr (command_copy, '$')) == NULL)	//if always ascii }, don't need g_utf8_strchr()
				{
					e2_output_print_error (_("No matching '$' found in action text"), FALSE);
					g_free (free_this);
					g_string_free (command_string, TRUE);
					return NULL;
				}
				else if (s > command_copy) //ignore $$
				{
					*s = '\0';
					gchar *newprefix = e2_utils_expand_macros (command_copy, NULL);
					if (newprefix <= (gchar *)1)
					{	//error or cancelled
						g_free (free_this);
						g_string_free (command_string, TRUE);
						return newprefix;
					}
					command_copy = s+1;
					prefix = newprefix;	//store prefix for use in rest of expansion
					//re-enter to expand %f etc in rest of string
					gchar *expinput = _e2_utils_expand_macros (command_copy, for_each, command);
					prefix = NULL;
					g_free (newprefix);
					g_free (free_this);
					if (expinput <= (gchar *)1)
					{	//error or cancelled
						g_string_free (command_string, TRUE);
						return expinput;
					}
					g_string_append (command_string, expinput);
					g_free (expinput);
					return g_string_free (command_string, FALSE);
				}
				break;
			default:
				g_string_append_c (command_string, '%');
				g_string_append_c (command_string, *s);
				break;
		}
	}
	g_string_append (command_string, command_copy);
	g_free (free_this);
	s = command_string->str;
	g_string_free (command_string, FALSE);
	return s;
}
/**
@brief helper function to do macro replacement
All macros are replaced at once, so nothing in the names is taken as another one.
@param text UTF-8 string, probably a command, to be processed
@param names NULL-terminated array of UTF-8 names. For any %p %f %e in @a text,
 they are quoted for use in a command, for any %%p %%f %%e they aren't

@return newly-allocated string, or NULL if there is no macro to be replaced
*/
static gchar *_e2_utils_replace_names (const gchar *text, gchar **names)
{
	GString *retval = NULL;
	const gchar *done = text;
	const gchar *p = text;
	while ((p = strchr (p, '%')) != NULL)	//if always ascii %, don't need g_utf8_strchr()
	{
		gboolean quoted = (*(p+1) != '%');
		const gchar *code = (quoted) ? p+1 : p+2;
		if (*code != 'p' && *code != 'f'
#ifdef E2_BADQUOTES
			&& *code != 'e'
#endif
			)
		{
			p++;
			continue;
		}
		if (retval == NULL)
			retval = g_string_sized_new (256);
		g_string_append_len (retval, done, p - done);
		gchar context = e2_command_open_quote (retval->str);
		done = p;
		p = code + 1;
		if (context == '$')	//literal text
			continue;
		done = p;
		gchar **name;
		for (name = names; *name != NULL; name++)
		{
			if (name != names)
				g_string_append_c (retval, ' ');
			if (quoted)
			{
				gchar *qp = e2_command_quote_name (*name, context);
				g_string_append (retval, qp);
				g_free (qp);
			}
#ifdef E2_BADQUOTES
			else if (*code == 'e')
			{
				//remove the quotes without un-escaping
				gchar *qp = e2_utils_quote_string (*name);
				g_string_append_len (retval, qp + 1, strlen (qp) - 2);
				g_free (qp);
			}
#endif
			else
				g_string_append (retval, *name);
		}
	}
	if (retval == NULL)
		return NULL;
	g_string_append (retval, done);
	return g_string_free (retval, FALSE);
}
/**
@brief replace instance(s) of macros [%]%e [%]%f and [%]%p in @a text, with @a itempath
This is intended for populating a generic command string with a specific item.
It differs from e2_utils_expand_macros() due to no distinction between [%]%p and
[%]%f (@a itempath always has full path).
@param text string to be processed
@param itempath replacement string (should be same encoding as @a text)

@return newly-allocated replacement string, or @a text if no replacement is actually needed
*/
gchar *e2_utils_replace_name_macros (const gchar *text, const gchar *itempath)
{
	gchar *names[2] = { (gchar *)itempath, NULL };
	gchar *retval = _e2_utils_replace_names (text, names);
	return (retval != NULL) ? retval : (gchar *)text;	//maybe un-allocated version
}
/**
@brief get the command which applies @a command to the item @a itempath
Any macros [%]%e [%]%f and [%]%p in @a command are replaced. If there are none,
the quoted path is appended.
@param command UTF-8 string
@param itempath absolute UTF-8 path of the item

@return newly-allocated string
*/
gchar *e2_utils_get_item_command (const gchar *command, const gchar *itempath)
{
	gchar *retval;
	const gchar *macro = e2_command_get_cd_macro (command);
	if (macro != NULL && (macro[2] == 'f' || macro[2] == 'p'))
	{
		//the whole path is for one directory, but don't expand anything in it
		gchar *qp = e2_command_quote_name (itempath, '\0');
		retval = g_strconcat ("cd ", qp, NULL);
		g_free (qp);
		return retval;
	}
	retval = e2_utils_replace_name_macros (command, itempath);
	if (retval == command)
	{
		//CHECKME may be bad if the command is an action e.g. file.view
		gchar *qp = e2_command_quote_name (itempath, '\0');
		retval = g_strconcat (command, " ", qp, NULL);
		g_free (qp);
	}
	return retval;
}
/**
@brief replace instance(s) of macros [%]%e [%]%f and [%]%p in @a text, with item(s) in @a names
Any %p will force a path to always be prepended for any %f, %e.
@param text UTF-8 string to be processed
@param path absolute UTF-8 path (with or without trailer), or NULL to use active pane dir
@param names array of selected items (localised)
@param single TRUE to use only the first item of @a array

@return newly-allocated replacement string, or @a text if no replacement done
*/
gchar *e2_utils_replace_multiname (const gchar *text, gchar *path, GPtrArray *names,
	gboolean single)
{
	guint i, count = (single && names->len > 1) ? 1 : names->len;
	if (count == 0)
		return (gchar *)text;

	const gchar *prefix = "", *separator = "";
	if (strstr (text, "%p") != NULL)
	{
		//get path from supplied parameter, or active pane
		prefix = (path != NULL) ? path : curr_view->dir;
		if (!g_str_has_suffix (prefix, G_DIR_SEPARATOR_S))
			separator = G_DIR_SEPARATOR_S;
	}

	gchar **paths = g_new0 (gchar *, count + 1);
	E2_SelectedItemInfo **iterator = (E2_SelectedItemInfo **) names->pdata;
	for (i = 0; i < count; i++, iterator++)
	{
		gchar *utf = F_FILENAME_FROM_LOCALE ((*iterator)->filename);
		paths[i] = g_strconcat (prefix, separator, utf, NULL);
		F_FREE (utf, (*iterator)->filename);
	}
	gchar *retval = _e2_utils_replace_names (text, paths);
	g_strfreev (paths);
	return (retval != NULL) ? retval : (gchar *)text;
}
/**
@brief construct a temporary local itemname by adding a suffix to @a localpath
The last element of the path is shortened if the name would be too long otherwise.
If it can't be determined whether an item with some name exists (e.g. because its
directory isn't accessible), that name is provided anyway. Then, any attempt to
use the name will fail and be reported accordingly.
@param localpath path of item to be processed, localised string
@return newly-allocated, localised, path string comprising the temp name
*/
gchar *e2_utils_get_tempname (const gchar *localpath)
{
#ifdef E2_VFS
	VPATH ddata;
	ddata.spacedata = NULL;
#endif
	gchar *temppath, *base = g_strdup (localpath);
	gchar *name = strrchr (base, G_DIR_SEPARATOR);
	name = (name == NULL) ? base : name + 1;
	guint i = 0;
	while (TRUE)
	{
		//no translation or utf-8 conversion needed
		if (i == 0)
			temppath = g_strconcat (base, ".tmp", NULL);
		else
			temppath = g_strdup_printf ("%s.tmp~%u", base, i);
		E2_ERR_DECLARE
#ifdef E2_VFS
		ddata.path = temppath;
		if (e2_fs_access2 (&ddata E2_ERR_PTR()))
#else
		if (e2_fs_access2 (temppath E2_ERR_PTR()))
#endif
		{
			gboolean shorten = E2_ERR_IS (ENAMETOOLONG) && *name != '\0';
			E2_ERR_CLEAR
			if (!shorten)
				break;
			//omit another character, all of its bytes if it's a UTF-8 one
			gchar *end = name + strlen (name) - 1;
			while (end > name && (*end & 0xC0) == 0x80)
				end--;
			*end = '\0';
		}
		else
			i++;
		g_free (temppath);
	}
	g_free (base);
	return temppath;
}
/**
@brief truncate @a path at the right-most separator, if any
Multiple adjacent separators are treated as one.
@param path path string to be processed
@param ignore_trailer TRUE to strip any trailing separator before checking

@return TRUE if parent path was created
*/
gboolean e2_utils_get_parent_path (gchar *path, gboolean ignore_trailer)
{
	gchar *s;
	gint len = strlen (path);
	if (ignore_trailer)
	{
		s = path + len - sizeof (gchar);
		if (s > path && *s == G_DIR_SEPARATOR)
		{
			*s = '\0';
			len -= sizeof (gchar);
		}
	}
#ifdef E2_VFSTMP
	//FIXME handle going past namespace root
#endif
	if (len == sizeof (gchar))
		return FALSE;	//path this short may be root or not, but can't have a parent
	s = strrchr (path, G_DIR_SEPARATOR);
	if (s == NULL)
		return FALSE;
	if (s > path)
	{
		while (*(--s) == G_DIR_SEPARATOR && s > path) {}
	}
	*(s + sizeof (gchar)) = '\0';
	return TRUE;
}
/**
@brief ensure path string @a path has appropriate separators and embedded relativities

Removes leading whitespace, superfluous separators, and "./", "../" from inside
@a path, but doesn't change any leading instance(s) of "../".
Appends separator if not one there already.
If possible, the returned string pointer will be the same as @a path, otherwise it
will be a reallocation of @a path.

@param path absolute or relative UTF-8 path string to be checked, must be freeable

@return UTF-8 path string, as clean as possible, may be same as @a path
*/
gchar *e2_utils_path_clean (gchar *path)
{
	g_strchug (path);	//trailing whitespace may be deliberate, but scrub any leading

	if (path[0] == G_DIR_SEPARATOR && e2_utils_pass_whitespace (path + sizeof (gchar)) == NULL)
		return path;
	//path is not just the file system root
	gchar *clean;
	gint l = strlen (path);
	//if path is already clean but without a trailing separator, we need extra
	//space anyway, might as well work in that space now, and save effort later
	if (*(path + l - sizeof(gchar)) != G_DIR_SEPARATOR)
	{
		clean = g_try_realloc (path, l + 2 * sizeof(gchar));	//typically == path
		CHECKALLOCATEDWARN (clean, return path;)
	}
	else
		clean = path;

	GPtrArray *elements = g_ptr_array_sized_new (10); //start large enough for most cases
	//parse the path into its elements
	gchar *s, *d;
	s = clean;
	g_ptr_array_add (elements, s);	//log start
	while (*s != '\0')
	{
		if (*s == G_DIR_SEPARATOR)
		{
			*s = '\0';
			s++;
			g_ptr_array_add (elements, s); //log next position in case it starts an element
		}
		else
			s++;
	}
	g_ptr_array_add (elements, s); //log closing '\0'
	//cleanups
	guint i;
	for (i = 0; i < elements->len; i++)
	{
		s = (gchar*) elements->pdata[i];
		if (*s == '.')
		{
			if (*(s + sizeof(gchar)) == '\0')
				*s = '\0';	//ignore "./"
			else if (*(s + sizeof(gchar)) == '.' && *(s + 2 * sizeof(gchar)) == '\0')
			{
				l = (gint)i - 1;
				while (l > -1)
				{
					s = (gchar*) elements->pdata[l];
					if (*s != '\0')
					{
						if (*s != '.' || *(s + sizeof(gchar)) != '.' || *(s + 2 * sizeof(gchar)) != '\0')
							break;
					}
					l--;
				}
				if (l > -1)
				{
					for (; l <= i; l++)
					{
						s = (gchar*) elements->pdata[l];
						*s = '\0';
					}
				}

			}
		}
	}
	//re"join"
	d = clean;
	if (*d == '\0')	//reinstate leading separator if any
	{
		*d = G_DIR_SEPARATOR;
		d += sizeof (gchar);
		i = 1;
	}
	else
		i = 0;

	for ( ; i < elements->len - 1; i++)
	{
		s = (gchar*) elements->pdata[i];
		if (*s != '\0')	//ignore elements that are cleaned
		{
			l = elements->pdata[i+1] - elements->pdata[i]; //l may or may not include a former separator
			if (s == d)	//commonly, the path was clean already, so nothing to change
			{
				d += l - sizeof(gchar);
			}
			else
			{
				//slide element down, append '/'
				guint k;
				for (k = 0; k < l; k++)
					*d++ = *s++;
				d -= sizeof(gchar);
			}
			if (*d != '\0')
				d += sizeof(gchar);
			*d = G_DIR_SEPARATOR;
			d += sizeof(gchar);
		}
	}
	*d = '\0';
	g_ptr_array_free (elements, TRUE);

	return clean;
}
/**
@brief ensure @a new_path is absolute and clean

Creates an absolute path string from a relative one, or if the supplied path is
already absolute, just makes sure it is 'clean'.
Works with UTF8 and non-UTF8 path strings.

@param base_dir path string which serves as 'prefix' for @a new_path if that is not absolute
@param new_path path string which is to be made absolute if not already so

@return newly-allocated, cleaned, absolute path with trailing separator
*/
gchar *e2_utils_translate_relative_path (const gchar *base_dir, const gchar *new_path)
{
	gchar *str = (g_path_is_absolute (new_path)) ?
		g_strdup (new_path): //copy so that e2_utils_path_clean() can work on it
		g_build_filename (base_dir, new_path, NULL);
	return (e2_utils_path_clean (str));
}
/**
@brief create relative path of @a src relative to @a dest
If @a src is not an absolute path, or has only the root directory in common with
@a dest, it is returned unchanged
This only works for ascii single-byte separator-characters in filepaths. It
expects path strings to be 'clean' i.e. no checks for multiple separators etc
@param src includes the path to be relativised, a localised string
@param dest includes the reference path, a localised string
@return newly-allocated localised path string
*/
gchar *e2_utils_create_relative_path (VPATH *src, VPATH *dest)
{
	const gchar *sp, *dp, *tsp;

	sp = VPCSTR(src);
#ifdef E2_VFS
	if (src->spacedata != dest->spacedata)
		return (g_strdup(sp));
#endif
	if (*sp != G_DIR_SEPARATOR)
		//not an absolute path, we don't want, or don't know how, to relativise
		return g_strdup (sp);

	dp = VPCSTR(dest);
	tsp = NULL;

	// skip common path
	while ((*sp != '\0') && (*sp == *dp))
	{
		sp += sizeof (gchar);
		if (*dp == G_DIR_SEPARATOR)
			tsp = sp; // remember latest 'tail' path
		dp += sizeof (gchar);
	}
	if (tsp == VPCSTR(src) + 1)
		//the root directory is all they have in common, so stay with the absolute path
		return g_strdup (VPCSTR(src));
	else if (tsp != NULL && *tsp != '\0')
	{
		GString *rel = g_string_sized_new (PATH_MAX);
		// insert non-common ancestor dirs (if any) as uplinks
		while (*dp != '\0')
		{
			if (*dp == G_DIR_SEPARATOR)
				g_string_append (rel, ".."G_DIR_SEPARATOR_S);  //.. applies in all languages ?
			dp += sizeof (gchar);
		}
		// and add tail path
		g_string_append (rel, tsp);
		return (g_string_free (rel, FALSE));
	}
	else	//whole path is the same (probably an overwrite happening)
		if (tsp == NULL)
			return g_strdup (VPCSTR(src));	//no separator in paths
	else
		return g_path_get_basename (VPSTR(src));
}
/**
@brief get unique temp dir name

@param id localised string to embed in returned basename, or NULL

@return newly-allocated path, utf8 string, no trailing "/"
*/
gchar *e2_utils_get_temp_path (const gchar *id)
{
	gchar *tmp = (id == NULL) ? "":(gchar *)id;
	const gchar *systmp = g_get_tmp_dir ();
	if (g_str_has_prefix (systmp, g_get_home_dir ()))
		tmp = g_strdup_printf ("%s"G_DIR_SEPARATOR_S"%s%s", systmp, BINNAME, tmp);
	else
		//in shared space, make user-identifiable temp dir
		tmp = g_strdup_printf ("%s"G_DIR_SEPARATOR_S"%d-%s%s", systmp, getuid (),
			BINNAME, tmp);
	//systmp, BINNAME and uid no. are all localised
	gchar *retval = e2_utils_get_tempname (tmp);
	g_free (tmp);
	tmp = retval;
	retval = D_FILENAME_FROM_LOCALE (tmp);
	g_free (tmp);
	return retval;
}
/*
@brief try to get a home dir for a path string like ~path (a specified user's home maybe with descendant(s))
This is fairly liberal about what may be in a user's name-string
@param path UTF8 string, possibly excluding the leading ~ that was found

@return newly allocated path with subtitution done, or NULL
**/
gchar *e2_utils_get_home_path (const gchar *utfpath)
{
	const gchar *s, *e;
	if (*utfpath == '~')
		s = ++utfpath;
	else
	{
		s = e2_utils_pass_whitespace ((gchar *)utfpath);
		if (s == NULL)
			return NULL;
		if (*s == '~')
			s++;
		else
			s = utfpath;	//no chug in this case
	}
	e = e2_utils_bare_strchr ((gchar *)s, ' ');
	if (e == NULL)
		e = s + strlen (s);
	gchar *temp = g_strndup (s, e - s);
	gchar *clean = e2_utils_unquote_string (temp);
	g_free (temp);
	if (clean == NULL)
		return NULL;
	temp = strchr (clean, G_DIR_SEPARATOR);
	if (temp != NULL)
	{
		if (temp == clean)
		{
			g_free (clean);
			return NULL;
		}
		*temp = '\0';
	}
	gchar *home;
	gchar *local = F_FILENAME_TO_LOCALE (clean);
	struct passwd *userinfo = getpwnam (local);
	if (userinfo == NULL || userinfo->pw_dir == NULL)
		home = NULL;
	else
	{
		gchar *utf = F_FILENAME_FROM_LOCALE (userinfo->pw_dir);
		if (temp != NULL)
			*temp = G_DIR_SEPARATOR;
		//FIXME handle any prior un-escaping
		home = g_strconcat (utf, (temp != NULL)?temp:"", e, NULL);
		F_FREE (utf, userinfo->pw_dir);
	}
	g_free (clean);
	F_FREE (local, clean);
	return home;
}
/**
@brief helper to check whether @a localpath meets conditions for a parent trash dir
@param localtrashpath absolute localised path of item to check, normally it has "Trash" suffix
@param real TRUE to test for non-link
@param sticky TRUE to test for sticky-bit set
@return TRUE if test(s) all passed
*/
static gboolean _e2_utils_check_valid_trash (const gchar *localtrashpath,
	gboolean real, gboolean sticky)
{
#ifdef E2_VFS
	VPATH ddata = { localtrashpath, NULL };
	if (e2_fs_access3 (&ddata, W_OK | X_OK E2_ERR_NONE()) == 0)
#else
	if (e2_fs_access3 (localtrashpath, W_OK | X_OK E2_ERR_NONE()) == 0)
#endif
	{
		struct stat sb;
		e2_fs_lstat
#ifdef E2_VFS
		(&ddata, &sb, NULL);	//won't fail since access3 succeeded
#else
		(localtrashpath, &sb);	//won't fail since access3 succeeded
#endif
		if (!S_ISDIR (sb.st_mode))
			return FALSE;
		if (real && S_ISLNK (sb.st_mode))
			return FALSE;
		if (sticky && !(sb.st_mode & S_ISVTX))
			return FALSE;
		//quick check for files inside Trash, don't bother with info
#ifdef E2_VFS
		ddata.path =
#else
		gchar *tf =
#endif
		e2_utils_strcat (localtrashpath, G_DIR_SEPARATOR_S"files");
		gboolean retval =
#ifdef E2_VFS
		(e2_fs_access3 (&ddata, W_OK | X_OK E2_ERR_NONE()) == 0);
#else
		(e2_fs_access3 (tf, W_OK | X_OK E2_ERR_NONE()) == 0);
#endif
		g_free
#ifdef E2_VFS
		((gchar *)ddata.path);
#else
		(tf);
#endif
		return retval;
	}
	return FALSE;
}
/**
@brief get path of trash directory relevant for @a localpath
This almost conforms to FDO trash spec, it looks for (but does not create) a
'native' and device-specific trash dir and defaults to the one in the user's
home dir. Not relevant for any namepace other than mounted filesystem.
Returned string will end with / or (if @a filesplace is TRUE) /files/
Device-specific returned string will have a UID before the sufffix.
@param localpath absolute localised path of item for which trash place is wanted, NULL for CWD
@param filesplace TRUE to append "files/" to the main trash path

@return pointer to newly-allocated UTF-8 pathstring, or NULL if there is none
*/
gchar *e2_utils_get_trash_path (gchar *localpath, gboolean filesplace)
{
	struct stat sb;
	gboolean freearg;
	if (localpath == NULL)
	{
		localpath = D_FILENAME_TO_LOCALE (curr_view->dir); //always dup, to avoid dirchange race
		freearg = TRUE;
	}
	else
		freearg = FALSE;

	if (e2_cl_options.trash_dir != NULL)
	{	//we can use the home trash dir if it's relevant
#ifdef E2_VFS
		VPATH ddata = { localpath, NULL }; //only work with native trash
		if (e2_fs_lstat (&ddata, &sb, NULL))
#else
		if (e2_fs_lstat (localpath, &sb E2_ERR_NONE()))
#endif
		{
			//FIXME handle error;
			printd (DEBUG, "lstat error: %s", g_strerror(errno));
			goto hometrash;
		}
		dev_t curr_dev = sb.st_dev;

#ifdef E2_VFS
		ddata.path =
#else
		const gchar *home =
#endif
		g_get_home_dir ();
#ifdef E2_VFS
		if (e2_fs_stat (&ddata, &sb, NULL))	//thru link ok
#else
		if (e2_fs_stat (home, &sb))	//thru link ok
#endif
		{
			//FIXME handle error;
			printd (DEBUG, "stat error: %s", g_strerror(errno));
			goto hometrash;
		}
		if (curr_dev == sb.st_dev)
			//want trash for device where home is located
			goto hometrash;
	}
	//find the top dir of the device where localpath is
#ifdef E2_VFSTMP
	FIXME
#endif
	gchar *dir = e2_fs_mount_get_enclosing_point (localpath);
	if (dir != NULL)
	{
		//try to access (but NOT create) a valid trash dir there
		gchar *tlocal = g_build_filename (dir, ".Trash", NULL);
		g_free (dir);
		dir = tlocal;
		gint myuid = getuid ();
		if (_e2_utils_check_valid_trash (tlocal, TRUE, TRUE))
			tlocal = g_strdup_printf ("%s"G_DIR_SEPARATOR_S"%d", tlocal, myuid);
		else
			tlocal = g_strdup_printf ("%s-%d", tlocal, myuid);
		g_free (dir);
		if (_e2_utils_check_valid_trash (tlocal, TRUE, FALSE))
		{
			gchar *utf = F_FILENAME_FROM_LOCALE (tlocal);
			dir = (filesplace) ?
					g_build_filename (utf, "files"G_DIR_SEPARATOR_S, NULL):
					g_strconcat (utf, G_DIR_SEPARATOR_S, NULL);
			if (freearg)
				g_free (localpath);
			g_free (tlocal);
			F_FREE (utf, tlocal);
			return dir;
		}
		g_free (tlocal);
	}
hometrash:
	if (freearg)
		g_free (localpath);
	if (e2_cl_options.trash_dir == NULL)
		return NULL;
	else
		return ((filesplace) ?
			g_build_filename (e2_cl_options.trash_dir, "files"G_DIR_SEPARATOR_S, NULL):
			g_strdup (e2_cl_options.trash_dir));
}
/**
@brief get a list of all valid trash paths for current user
This almost conforms to FDO trash spec, it looks for (but does not create) a
device-specific trash dir and the one in the user's home dir
Not relevant for any namepace other than mounted filesystem.
Each returned trashpath has no trailer, typically it has UID or "Trash" suffix
@return list of absolute localised trashpath strings, or NULL if no trashes present
*/
GList *e2_utils_get_trash_all (void)
{
	gint myuid = getuid ();
	gchar *tlocal;
	GList *member;
	GList *trashes = NULL;
	GList *mounts = e2_fs_mount_get_mounts_list ();	//list of UTF-8 paths other than /
	mounts = g_list_prepend (mounts, g_strdup (G_DIR_SEPARATOR_S));
	for (member = mounts; member != NULL; member = member->next)
	{
		gchar *point = (gchar *)member->data;
		gchar *dir = F_FILENAME_TO_LOCALE (point);
		//try to access (but NOT create) a valid trash dir there
		tlocal = g_build_filename (dir, ".Trash", NULL);
		F_FREE (dir, point);
		dir = tlocal;
		if (_e2_utils_check_valid_trash (tlocal, TRUE, TRUE))
			tlocal = g_strdup_printf ("%s"G_DIR_SEPARATOR_S"%d", tlocal, myuid);
		else
			tlocal = g_strdup_printf ("%s-%d", tlocal, myuid);
		g_free (dir);
		if (_e2_utils_check_valid_trash (tlocal, TRUE, FALSE))
			trashes = g_list_prepend (trashes, tlocal);
		else
			g_free (tlocal);
	}
	e2_list_free_with_data (&mounts);
	if (trashes != NULL && trashes->next != NULL)
		trashes = g_list_reverse (trashes);

	if (e2_cl_options.trash_dir != NULL)
	{
		tlocal = D_FILENAME_TO_LOCALE (e2_cl_options.trash_dir);
		if (_e2_utils_check_valid_trash (tlocal, FALSE, FALSE))
		{
			//ignore miniscule risk that this dir is already listed
			*(tlocal + strlen (tlocal) - sizeof (gchar)) = '\0';	//no trailer wanted
			trashes = g_list_prepend (trashes, tlocal);
		}
		else
			g_free (tlocal);
	}
	return trashes;
}
/**
@brief get output-pane font name

@return string with the name
*/
const gchar *e2_utils_get_output_font (void)
{
	gchar *fntname;
	if (e2_option_bool_get ("custom-output-font"))
	{
		fntname = e2_option_str_get ("output-font");
		if (*fntname == '\0')
			fntname = NULL;
	}
	else
		fntname = NULL;
	if (fntname == NULL)
	{
		//callers use the name transiently, so keep only the latest theme copy
		static gchar *theme_font = NULL;
		g_free (theme_font);
		theme_font = NULL;
		GtkSettings* defs = gtk_settings_get_default ();
		g_object_get (G_OBJECT (defs), "gtk-font-name", &theme_font, NULL);
		if (theme_font == NULL)	//CHECKME needed ?
		{
			printd (WARN, "No default font detected");
			fntname = "Sans 10";
		}
		else
			fntname = theme_font;
	}
	return fntname;
}
/**
@brief update gtk properties like menu delays

Update gtk internal properties, e.g. menu popup and popdown delays.
This function is usually called after configuration changes to update
the gtk properties.

@return
*/
void e2_utils_update_gtk_settings (void)
{
	GtkSettings *defs = gtk_settings_get_default ();
	//CHECKME cache original values & revert @ session-end ?
#ifndef USE_GTK3_10
	gint delay = e2_option_int_get ("submenu-up-delay");
	//be on the safe side
	if (delay < 0) delay = 0;
	gtk_settings_set_long_property (defs, "gtk-menu-popup-delay", delay,
		"XProperty");
	delay = e2_option_int_get ("submenu-down-delay");
	if (delay < 0) delay = 0;
	gtk_settings_set_long_property (defs, "gtk-menu-popdown-delay", delay,
		"XProperty");
# ifdef USE_GTK2_12
	gtk_settings_set_long_property (defs, "gtk-auto-mnemonics", FALSE,
		"XProperty");
# endif
#endif
	//set double-click interval threshold to gtk's value
	g_object_get (G_OBJECT (defs), "gtk-double-click-time", &click_interval, NULL);
	if (click_interval < E2_CLICKINTERVAL)
	{
		click_interval = E2_CLICKINTERVAL;
		g_object_set (G_OBJECT (defs), "gtk-double-click-time", E2_CLICKINTERVAL, NULL);
	}
}

/**
@brief append the collected element of a path to the arrays of @a wdata
@param wdata pointer to data for the search
@param name the name without quoting
@param pattern the name as a pattern, in which "\" precedes each literal wildcard
@param wild TRUE if there's any wildcard in the pattern

@return
*/
static void _e2_utils_add_wild_element (E2_WildData *wdata, GString *name,
	GString *pattern, gboolean wild)
{
	g_ptr_array_add (wdata->names, g_strdup (name->str));
	g_ptr_array_add (wdata->patterns, (wild) ? g_strdup (pattern->str) : NULL);
	g_string_truncate (name, 0);
	g_string_truncate (pattern, 0);
}
/**
@brief split a segment of a commandline into the elements of a path

Quotes and escapes are interpreted like g_shell_parse_argv() does it, so that
quoted or escaped wildcard characters are ordinary ones.
@param string utf-8 string, a whitespace-separated segment of a commandline
@param wdata pointer to data, whose arrays are filled here

@return TRUE if there's any wildcard
*/
static gboolean _e2_utils_split_wild_segment (const gchar *string, E2_WildData *wdata)
{
	gboolean anywild = FALSE, wild = FALSE;
	gchar quote = '\0';
	GString *name = g_string_new (NULL);
	GString *pattern = g_string_new (NULL);
	const gchar *p;
	for (p = string; *p != '\0'; p++)
	{
		gchar c = *p;
		gboolean literal = (quote != '\0');
		if (literal && c == quote)
		{
			quote = '\0';
			continue;
		}
		if (!literal && (c == '\'' || c == '"'))
		{
			quote = c;
			continue;
		}
		if (c == '\\' && quote != '\'' && p[1] != '\0'
			&& (!literal || strchr ("$`\"\\\n", p[1]) != NULL))
		{
			c = *++p;
			if (c == '\n')	//continued line
				continue;
			literal = TRUE;
		}

		if (c == G_DIR_SEPARATOR)
		{
			_e2_utils_add_wild_element (wdata, name, pattern, wild);
			wild = FALSE;
			continue;
		}
		if ((c == '*' || c == '?') && !literal)
			anywild = wild = TRUE;
		else if (c == '*' || c == '?' || c == '\\')
			g_string_append_c (pattern, '\\');
		g_string_append_c (pattern, c);
		g_string_append_c (name, c);
	}
	_e2_utils_add_wild_element (wdata, name, pattern, wild);
	g_string_free (name, TRUE);
	g_string_free (pattern, TRUE);
	return anywild;
}
/**
@brief skip a character of a string which should be, but may not be, valid utf-8
@param string pointer into the string, not at its end

@return pointer to the next character
*/
static const gchar *_e2_utils_next_char (const gchar *string)
{
	do
		string++;
	while ((*string & 0xC0) == 0x80);
	return string;
}
/**
@brief check whether @a name matches @a pattern
@param pattern string with wildcards "*" and "?", others are preceded by "\"
@param name utf-8 string

@return TRUE if the whole name matches
*/
static gboolean _e2_utils_match_wild_name (const gchar *pattern, const gchar *name)
{
	const gchar *star = NULL, *retry = NULL;
	//as for shells, hidden items must be asked for
	if (*name == '.' && *pattern != '.')
		return FALSE;
	while (*name != '\0')
	{
		if (*pattern == '*')
		{
			star = ++pattern;
			retry = name;
			continue;
		}
		if (*pattern == '?')
		{
			pattern++;
			name = _e2_utils_next_char (name);
			continue;
		}
		const gchar *p = (*pattern == '\\') ? pattern + 1 : pattern;
		if (*p == *name)
		{
			pattern = p + 1;
			name++;
		}
		else if (star != NULL)
		{	//let the last "*" match one character more
			pattern = star;
			name = retry = _e2_utils_next_char (retry);
		}
		else
			return FALSE;
	}
	while (*pattern == '*')
		pattern++;
	return (*pattern == '\0');
}
/**
@brief helper function to find items which match a pattern
Arrives with BGL open/off
Note: to eliminate BGL-racing, no UI-change from here
@param parent UNUSED absolute path of dir being processed, localised string with or without trailer
@param itemname name of discovered item, localised string
@param found pointer to store for list of utf-8 names
@param pattern the pattern for desired items

@return TRUE to signal the read has not been aborted
*/
static gboolean _e2_utils_drcb_match_wild (VPATH *parent,
	const gchar *itemname, GList **found, const gchar *pattern)
{
	if (strcmp (itemname, "..") != 0 && strcmp (itemname, ".") != 0)
	{
		gchar *utfname = F_FILENAME_FROM_LOCALE (itemname);
		if (_e2_utils_match_wild_name (pattern, utfname))
			*found = g_list_prepend (*found, g_strdup (utfname));
		F_FREE (utfname, itemname);
	}
	return TRUE;
}
/**
@brief recursively find items which match the path elements in @a wdata
Until the last element, the first item for which there's something matching
below it is used. All matches of the last element are used.
Expects BGL to be open
@param wdata pointer to data for the search
@param depth index of the element to match
@param path absolute path of the directory to search in, utf-8 string with trailer
@param shown the same path, as it must be in the results, with trailer or empty

@return TRUE if anything was found
*/
static gboolean _e2_utils_match_wild_path (E2_WildData *wdata, guint depth,
	const gchar *path, const gchar *shown)
{
	const gchar *name = (const gchar *) g_ptr_array_index (wdata->names, depth);
	gchar *pattern = (gchar *) g_ptr_array_index (wdata->patterns, depth);
	gboolean last = (depth == wdata->names->len - 1);
	const gchar *trailer = (last && !wdata->dirs) ? NULL : G_DIR_SEPARATOR_S;
	gboolean found = FALSE;
	struct stat statbuf;
	GList *matches, *member;

	if (pattern == NULL)
		matches = g_list_append (NULL, g_strdup (name));
	else
	{
		gchar *local = F_FILENAME_TO_LOCALE (path);
#ifdef E2_VFS
		VPATH ddata = { local, NULL };	//local places only
		matches = (GList *)e2_fs_dir_foreach (&ddata,
#else
		matches = (GList *)e2_fs_dir_foreach (local,
#endif
			E2_DIRWATCH_NO, _e2_utils_drcb_match_wild, pattern, NULL E2_ERR_NONE());
		F_FREE (local, path);
		if (E2DREAD_FAILED (matches))
			return FALSE;
		matches = g_list_sort (matches, (GCompareFunc) strcmp);
	}

	for (member = matches; member != NULL; member = member->next)
	{
		name = (const gchar *) member->data;
		gchar *itempath = g_strconcat (path, name, trailer, NULL);
		gchar *itemshown = g_strconcat (shown, name, trailer, NULL);
		gchar *local = F_FILENAME_TO_LOCALE (itempath);
#ifdef E2_VFS
		VPATH sdata = { local, NULL };
#define LOCALITEM &sdata
#else
#define LOCALITEM local
#endif
		//items which weren't read from the directory might not exist
		gboolean valid = (last && !wdata->dirs) ?
			(pattern != NULL || e2_fs_lstat (LOCALITEM, &statbuf E2_ERR_NONE()) == 0):
			(e2_fs_stat (LOCALITEM, &statbuf E2_ERR_NONE()) == 0 && S_ISDIR (statbuf.st_mode));
#undef LOCALITEM
		if (valid && last)
		{
			gchar *quoted = g_shell_quote (itemshown);
			if (wdata->expanded->len > 0)
				g_string_append_c (wdata->expanded, ' ');
			g_string_append (wdata->expanded, quoted);
			g_free (quoted);
			found = TRUE;
		}
		else if (valid)
			found = _e2_utils_match_wild_path (wdata, depth + 1, itempath, itemshown);
		F_FREE (local, itempath);
		g_free (itempath);
		g_free (itemshown);
		if (found && !last)
			break;
	}
	e2_list_free_with_data (&matches);
	return found;
}
/**
@brief replace any wildcard character(s) '*' and '?' in @a string
Quoted or escaped wildcard characters are literal.
If it includes path separator(s), any wildcard in path element(s) before the
last one is replaced by the first valid match. Any wildcard in the last (or only)
path segment is expanded to all matches, with prepended path if appropriate.
Hidden items are matched only if the element begins with '.'. A trailing
separator restricts the matches to directories.
Expects BGL closed once
@param string a whitespace-separated "segment" of a commandline utf-8 string maybe with wildcard(s) to replace

@return newly-allocated string, quoted matches, or a copy of @a string if nothing matches
*/
static gchar *_e2_utils_match_wild_segment (const gchar *string)
{
	E2_WildData wdata;
	wdata.names = g_ptr_array_new ();
	wdata.patterns = g_ptr_array_new ();
	wdata.expanded = g_string_new (NULL);

	if (_e2_utils_split_wild_segment (string, &wdata))
	{
		guint i, start = 0, count = wdata.names->len;
		wdata.dirs = FALSE;
		//any trailing separators
		while (count > 1 && *((gchar *) g_ptr_array_index (wdata.names, count - 1)) == '\0')
		{
			wdata.dirs = TRUE;
			count--;
			g_free (g_ptr_array_remove_index (wdata.names, count));
			g_ptr_array_remove_index (wdata.patterns, count);	//NULL
		}
		gchar *path, *shown;
		if (count > 1 && *((gchar *) g_ptr_array_index (wdata.names, 0)) == '\0')
		{	//absolute path
			path = g_strdup (G_DIR_SEPARATOR_S);
			shown = g_strdup (path);
			start = 1;
		}
		else
		{
#ifdef E2_VFSTMP
	//FIXME dir when not mounted local
#else
			path = g_strdup (curr_view->dir);
#endif
			//use a relative path if that's explicit, the last element doesn't matter
			for (i = 0; i < count - 1; i++)
				if (g_ptr_array_index (wdata.patterns, i) != NULL)
					break;
			shown = g_strdup ((i < count - 1) ? path : "");
		}

		OPENBGL	//needed for dirforeach
		_e2_utils_match_wild_path (&wdata, start, path, shown);
		CLOSEBGL
		g_free (path);
		g_free (shown);
	}
	if (wdata.expanded->len == 0)
		g_string_assign (wdata.expanded, string);

	g_ptr_array_foreach (wdata.names, (GFunc) g_free, NULL);
	g_ptr_array_free (wdata.names, TRUE);
	g_ptr_array_foreach (wdata.patterns, (GFunc) g_free, NULL);
	g_ptr_array_free (wdata.patterns, TRUE);
	return g_string_free (wdata.expanded, FALSE);
}
/**
@brief replace any wildcard character(s) '*' and '?' in commandline UTF-8 string @a raw
@a raw may include whitespace gap(s), in which case each gap-separated "element"
is separately handled.
See _e2_utils_match_wild_segment() about the matching.
@param raw string maybe with wildcard(s) to replace

@return @a raw, or a replacement string with wildcards replaced
*/
gchar *e2_utils_replace_wildcards (gchar *raw)
{
	//quick check
	if (strchr (raw, '*') == NULL	//if always ascii ;, don't need g_utf8_strchr()
		&& strchr (raw, '?') == NULL)	//if always ascii ;, don't need g_utf8_strchr()
		return raw;

	GString *expanded = g_string_new (NULL);
	const gchar *p = raw;
	while (*p != '\0')
	{
		if (*p == ' ' || *p == '\t' || *p == '\n')
		{
			g_string_append_c (expanded, *p++);
			continue;
		}
		const gchar *start = p;
		gchar quote = '\0';
		while (*p != '\0')
		{
			if (*p == '\\' && quote != '\'' && p[1] != '\0')
				p++;
			else if (quote != '\0')
			{
				if (*p == quote)
					quote = '\0';
			}
			else if (*p == '\'' || *p == '"')
				quote = *p;
			else if (*p == ' ' || *p == '\t' || *p == '\n')
				break;
			p++;
		}
		gchar *segment = g_strndup (start, p - start);
		gchar *matches = _e2_utils_match_wild_segment (segment);
		g_string_append (expanded, matches);
		g_free (matches);
		g_free (segment);
	}

	return g_string_free (expanded, FALSE);
}
/**
@brief get a single variable value
@param variable pointer to store for input variable and replacement string, if any
@a variable must be freeable
@return TRUE if @a variable has been subsituted
*/
gboolean e2_utils_get_variable (gchar **variable)
{
	gboolean retval = FALSE;
	if (variable != NULL && *variable != NULL)
	{
		g_strstrip (*variable);
		while (**variable == '$')
		{
			gchar *value = e2_utils_replace_vars (*variable, FALSE);
			if (!strcmp (value, *variable))
				break;
			g_free (*variable);
			*variable = value;
			retval = TRUE;
		}
	}
	return retval;
}
static gchar *dollar = "$";
/**
@brief update quotation state
@param string the next part of some text
@param quote store for the quote-character which is open at the start and at the
 end of @a string, or 0

@return pointer to the end of @a string
*/
static const gchar *_e2_utils_scan_quotes (const gchar *string, gchar *quote)
{
	while (*string != '\0')
	{
		if (*string == '\\' && *quote != '\'' && string[1] != '\0')
			string++;	//the next one is escaped
		else if (*quote == *string)
			*quote = '\0';
		else if (*quote == '\0' && (*string == '\'' || *string == '"'))
			*quote = *string;
		string++;
	}
	return string;
}
/**
@brief add segment to the replacement string

Empty strings are ignored. The index for the next segment
is updated, and the quotation state also.

@param string string to record
@param join pointer to the array of segments of the replacement string
@param join_count pointer to index of the next segment
@param quote store for the quote-character which is open, or 0

@return
*/
static void _e2_utils_replace_vars_add (const gchar *string, const gchar *join[],
	gint *join_count, gchar *quote)
{
	if (*string != '\0') //no point in adding empty strings
	{
		join[*join_count] = string;
		(*join_count)++;
		_e2_utils_scan_quotes (string, quote);
	}
}
/**
@brief add original segment to the replacement string

To avoid leaks, this adds 2 segments - one with just the
separator "$" and the second with the ignored segment
of the original string.
The quotation state is updated.

@param string string to record
@param join pointer to the array of segments of the replacement string
@param join_count pointer to index of the next segment
@param quote store for the quote-character which is open, or 0

@return
*/
static void _e2_utils_replace_vars_ignore (const gchar *string, const gchar *join[],
	gint *join_count, gchar *quote)
{
	join[*join_count] = dollar;
	(*join_count)++;
	_e2_utils_replace_vars_add (string, join, join_count, quote);
}
/**
@brief replace variables in a string

Replaces all relevant '~' characters, and all valid internal or environment
variables and option variables, in @a raw.
~ will be replaced if preceeded by nothing or whitespace, and followed by
nothing or '/' or (possibly, depending on @a rawpath) by whitespace.
Environment references and internal variables must have the form @c \$VAR or
@c \${VAR} where @c VAR is the name of the variable. Internal variables get
precedence over environment variable with the same name.
As a special case, $$ will be replaced by active directory (without trailing /),
in effect = `pwd`
Option references must have the form @c \$[VAR] where @c VAR is the 'internal'
name of the option.
Unrecognised variables are ignored. Environment variables inside single
parentheses are ignored. Strings prefaced by "\$" are ignored.

@code
gchar *str = e2_utils_replace_vars ("my home is \${HOME} and my e2 terminal is \$[command-xterm]");
@endcode

@param raw utf string maybe with variable(s) etc to replace
@param rawpath TRUE to constrain "~" expansion consistent with a single path string

@return newly allocated string, with variables (if any) replaced as appropriate
*/
gchar *e2_utils_replace_vars (gchar *raw, gboolean rawpath)
{
//	printd (DEBUG, "e2_utils_replace_vars (raw:%s)", raw);
	gchar *s = g_strdup (raw), *p = s, *freeme;
	gchar quote = '\0';	//the open quote-character, if any
	while (*p != '\0')
	{
		if (*p == '\\' && quote != '\'' && p[1] != '\0')
			p++;	//the next one is escaped
		else if (*p == quote)
			quote = '\0';
		else if (quote == '\0' && (*p == '\'' || *p == '"'))
			quote = *p;
		else if (*p == '~')	//always ASCII ~, don't need UTF-8 handler
		{	//check if tilde is outside quotes
			if (quote == '\0')
			{ //found a candidate for replacement
				if (p == s || *(p-1) == ' ' || *(p-1) == '\t' ) //preceeded by nothing or whitespace
				{
					register gchar c = *(p+1);
					if ( c == '\0'	//~ is last char in string
					 ||  c == G_DIR_SEPARATOR //or followed by '/'
					|| ((c == ' ' || c == '\t') && !rawpath))	//or a stand-alone not in a clean path
					{
						*p = '\0';
						freeme = s;
						s = g_strconcat (s, "${HOME}", p+1, NULL);
						p = s + (p - freeme);
						g_free (freeme);
						continue;
					}
					else if (c != ' ' && c != '\t')
					{
						freeme = e2_utils_get_home_path (p);
						if (freeme != NULL)
						{
							*p = '\0';
							p = s;
							s = g_strconcat (s, freeme, NULL);
							g_free (freeme);
							freeme = p;
							p = s + strlen (p);
							g_free (freeme);
							continue;
						}
					}
				}
			}
		}
		p++;
	}

	//replace $... occurrences, taking quoting into account
	if (strchr (s, '$') != NULL)	//if always ascii $, don't need g_utf8_strchr()
	{
		//break into pieces and count them
		gchar **split = g_strsplit (s, "$", -1);
		gint split_count = 0;
		while (split[split_count] != NULL)
			split_count++;
		//init the stack-store for the pieces of the replacement string
		//join[] members are shared with split[] or otherwise const, so don't clean
		const gchar *join[split_count * 2 + 1];
		gint join_count = 0;
		quote = '\0';
		gchar *rest;

		_e2_utils_replace_vars_add (split[0], join, &join_count, &quote);	//save any segment before the 1st '$'

		gint i;
		//scan from after 1st '$'
		for (i = 1; i < split_count; i++)
		{
			if (*split[i] == '\0')	//2 '$' chars in a row, or single trailing '$'
			{
				if (split[i+1] != NULL) //not a trailing '$'
				{
					gchar *cwd;
#ifdef E2_VFSTMP
	//FIXME dir when not mounted local
#else
					//CHECKME special-case a string like cd [<path>]$$[<path2>] ?
					if (i > 0 && g_str_has_suffix (split[i-1], G_DIR_SEPARATOR_S))
						cwd = g_strdup (curr_view->dir + sizeof (gchar)); //don't want adjacent separators
					else
						cwd = g_strdup (curr_view->dir);
#endif
					//generally strip trailer
					gint len = strlen (cwd);
					if (len > 1)
						*(cwd + len - 1) = '\0';
					_e2_utils_replace_vars_add (cwd, join, &join_count, &quote);
				}
				else	//trailing '$'
					if (*split[i-1] != '\0' //not a trailing "$$"
						|| i == 1)	//just a single "$"
						_e2_utils_replace_vars_add ("$", join, &join_count, &quote);
			}
			else if (g_str_has_suffix (split[i-1], "\\")	//escaped '$'
					  || *split[i] == '(')	//shell command
				_e2_utils_replace_vars_ignore (split[i], join, &join_count, &quote);

			else if (*split[i] == '[')	//option to replace
			{
				//no protection check for internal vars
				gchar *rest = strchr (split[i], ']'); //if always ascii ], don't need g_utf8_strchr()
				if (rest != NULL)
				{
					*rest++ = '\0';
					E2_OptionSet *set = e2_option_get (split[i]+1);
					if (set != NULL)
					{
						join[join_count++] = e2_option_str_get_direct (set);
						_e2_utils_replace_vars_add (rest, join, &join_count, &quote);
					}
					else
					{
						*(--rest) = ']';
						_e2_utils_replace_vars_ignore (split[i], join, &join_count, &quote);
					}
				}
				else
					_e2_utils_replace_vars_ignore (split[i], join, &join_count, &quote);
			}

			else if (*split[i] == '{')	//variable to replace
			{
				//make sure separator was outside ' '
				if (quote == '\'')
					_e2_utils_replace_vars_ignore (split[i], join, &join_count, &quote);
				else
				{
					rest = strchr (split[i], '}');	//if always ascii }, don't need g_utf8_strchr()
					if (rest != NULL)
					{
						*rest++ = '\0';
						const gchar *env = e2_command_get_variable_value (split[i]+1, NULL);
						if (env == NULL)
							env = g_getenv (split[i]+1);
						if (env != NULL)
						{
							join[join_count++] = (gchar *) env;
							_e2_utils_replace_vars_add (rest, join, &join_count, &quote);
						}
						else
						{
							*(--rest) = '}';
							_e2_utils_replace_vars_ignore (split[i], join, &join_count, &quote);
						}
					}
					else
						_e2_utils_replace_vars_ignore (split[i], join, &join_count, &quote);
				}
			}
			else	//something else (maybe a variable)
			{
				//make sure separator was outside ' '
				if (quote == '\'')
					_e2_utils_replace_vars_ignore (split[i], join, &join_count, &quote);
				else
				{
					gchar c = 0;
					gchar *st;
					//the variable may not be surrounded by whitespace
					//e.g. in a string like cd [<path>]$VAR[<path2>]
					//but this does help focus a bit
					rest = e2_utils_find_whitespace (split[i]);
					if (quote == '"')
					{	//inside double-quote
						st = strchr (split[i], '"');
						if (st != NULL && (rest == NULL || st < rest))
							rest = st;
					}
					if (rest != NULL)
					{
						c = *rest;
						*rest = '\0';
					}
					//split[i] is now a string of length > 0, possibly with a variable as its prefix
					const gchar *tail = "";
					const gchar *value = e2_command_get_variable_value (split[i], &tail);
					if (value == NULL)
					{
						//not an internal variable, maybe it's external
						//this works only if $VAR is followed by 0 or whitespace
						//otherwise, must use ${VAR}
						st = F_FILENAME_TO_LOCALE (split[i]);
						value = g_getenv (st);
						F_FREE (st, split[i]);
						if (rest != NULL)
							tail = rest;	//the text after the name must remain
					}

					if (rest != NULL)
						*rest = c;

					if (value != NULL)
					{
						join[join_count++] = value;
						_e2_utils_replace_vars_add (tail, join, &join_count, &quote);
					}
					else if (i > 1 && *split[i-1] == '\0') //double '$'
						_e2_utils_replace_vars_add (split[i], join, &join_count, &quote);
					else
						_e2_utils_replace_vars_ignore (split[i], join, &join_count, &quote);
				}
			}
		}
		join[join_count] = NULL;
		g_free (s);
		s = g_strjoinv (NULL, (gchar**)join);

		g_strfreev (split);
	}
	return s;
}
/**
@brief get coordinates of @a widget relative to its current screen
@param widget the activated widget whose position is to be calculated
@param x pointer to gint storage for the x (left) coordinate
@param y pointer to gint storage for the y (top) coordinate
@return
*/
void e2_utils_get_abs_pos (GtkWidget *widget, gint *x, gint *y)
{
#ifdef USE_GTK2_18
	if (gtk_widget_is_toplevel (widget))
#else
	if (GTK_WIDGET_TOPLEVEL (widget))
#endif
		gdk_window_get_position (
#ifdef USE_GTK2_14
		gtk_widget_get_window (widget),
#else
		widget->window,
#endif
		x, y);
	else
	{
		GtkWidget *current = widget;
		while (
#ifdef USE_GTK2_18
			!gtk_widget_get_has_window (current)
#else
			GTK_WIDGET_NO_WINDOW (current)
#endif
			&& (current = gtk_widget_get_parent(current)) != NULL) {}
		if (current == NULL)	//should never happen
			current = app.main_window;
		GdkWindow *window =
#ifdef USE_GTK2_14
			gtk_widget_get_window (current);
#else
			current->window;
#endif
		gint lx, ly;
		gdk_window_get_origin (window, &lx, &ly);

#ifdef USE_GTK2_18
		GtkAllocation alloc;
		gtk_widget_get_allocation (widget, &alloc);
		lx += alloc.x;
		ly += alloc.y;
#else
		lx += widget->allocation.x;
		ly += widget->allocation.y;
#endif
		*x = lx;
		*y = ly;
	}
}
#ifdef USE_GTK3_0
/**
@brief log modifiers-mask when key is pressed or released on @a widget

Called only when event->is_modifier is TRUE. Event->state is not set, for this
modifier at least, when a mod-key is pressed. So we check the long way.

@param widget the focused widget when a key was pressed or released

@return
*/
void e2_utils_save_state (GtkWidget *widget)
{
#ifdef USE_GTK3_20
	GdkSeat *seat = gdk_display_get_default_seat (gdk_display_get_default());
	GdkDevice *device = gdk_seat_get_pointer (seat);
#else
	GdkDeviceManager *manager = gdk_display_get_device_manager (gdk_display_get_default());
	GdkDevice *device = gdk_device_manager_get_client_pointer (manager);
#endif
	if (device != NULL)
	{
		GdkWindow *win = gdk_device_get_window_at_position (device, NULL, NULL);
		if (win != NULL)
		{
			GdkModifierType log = 0;
			gdk_device_get_state (device, win, NULL, &log);
#ifdef DEBUG_MESSAGES
			log &= E2_MODIFIER_MASK;
			printd (DEBUG, "Mod-keys mask now is %u", log);
			g_object_set_data (G_OBJECT (widget), "e2_keymods", GUINT_TO_POINTER(log));
#else
			g_object_set_data (G_OBJECT (widget), "e2_keymods", GUINT_TO_POINTER(log & E2_MODIFIER_MASK));
#endif
		}
	}
}
/**
@brief get mask for modifier key(s) currently pressed on @a widget

@param widget the focused widget when a key was previously pressed or released

@return the modifier flags
*/
GdkModifierType e2_utils_get_savedstate (GtkWidget *widget)
{
	return GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (widget), "e2_keymods"));
}
#else //ndef USE_GTK3_0
//on gtk 3.0 at least, this doesn't work, returned mask is always 0
/**
@brief get current modifiers-mask, in raw form
CHECKME maybe needs BGL closed ?
@return bitmask of modifiers
*/
GdkModifierType e2_utils_get_modifiers (void)
{
	GdkModifierType mask = 0;
	if (!gtk_get_current_event_state (&mask))
	{
		GdkDisplay *display =
			gdk_display_manager_get_default_display (gdk_display_manager_get());
		gdk_display_get_pointer (display, NULL, NULL, NULL, &mask);	//CHECKME any pointer ?
	}
//	guint modifiers = gtk_accelerator_get_default_mod_mask ();
//	return mask & modifiers;
	return mask;
}
#endif
#ifdef USE_GTK3_0 //CHECKME devices
/**
@brief get a list of pointer-type GdkDevice's which are associated with @a widget

@param widget the widget to be checked, or NULL for any widget

@return allocated list of devices, or NULL. The list itself should be freed by
 the caller, but the data must not be altered
*/
static GList *_e2_utils_get_pointer_devices_for_widget (GtkWidget *widget)
{
	GdkWindow *wwin;
	if (widget != NULL)
	{
		wwin = gtk_widget_get_window (widget);
		if (wwin == NULL)
			return NULL;
	}
	else
		wwin = NULL;
#ifdef USE_GTK3_20
	GdkSeat *seat = gdk_display_get_default_seat (gdk_display_get_default());
	GList *devices = gdk_seat_get_slaves (seat, GDK_SEAT_CAPABILITY_ALL_POINTING);
#else
	GdkDeviceManager *manager = gdk_display_get_device_manager (gdk_display_get_default());
	GList *devices = gdk_device_manager_list_devices (manager, GDK_DEVICE_TYPE_MASTER);
#endif
	if (devices != NULL)
	{
		GList *member;
		for (member = devices; member != NULL; member = member->next)
		{
			GdkDevice *dev = (GdkDevice *)member->data;
			if (gdk_device_get_mode (dev) != GDK_MODE_WINDOW)
			{
				member->data = NULL;
				continue;
			}
			GdkInputSource type = gdk_device_get_source (dev);
			if (type == GDK_SOURCE_KEYBOARD || type == GDK_SOURCE_ERASER)
			{
				member->data = NULL;
				continue;
			}

			GdkWindow *dwin = gdk_device_get_window_at_position (dev, NULL, NULL);
			if (dwin == NULL || (wwin != NULL && wwin != dwin))
			{
				member->data = NULL;
				continue;
			}
		}
		devices = g_list_remove_all (devices, NULL);
	}
	return devices;
}
/**
@brief get the position of the (or a) pointer-device associated with @a widget,
 during the processing of some event
Works fastest during button-press and button-release events.
This func accesses X11, so should be called only with BGL closed.
Returned coordinates are relative to the upper left corner of @a widget ->window.

@param widget the widget relative to which the position is wanted
@param x pointer to store for device X-coordinate, or NULL
@param y pointer to store for device Y-coordinate, or NULL

@return TRUE if the position(s) are set, else FALSE
*/
gboolean e2_utils_get_pointer_position (GtkWidget *widget, gint *x, gint *y)
{
	GdkDevice *device;
	GdkEvent *event = gtk_get_current_event ();
	if (event != NULL && (event->type == GDK_BUTTON_PRESS || event->type == GDK_BUTTON_RELEASE))
		device = gdk_event_get_device (event);
	else
	{
		GList *devs = _e2_utils_get_pointer_devices_for_widget (widget);
		if (devs != NULL)
		{
			device = g_list_last (devs)->data;
			g_list_free (devs);
		}
		else
			device = NULL;
	}
	if (event != NULL) gdk_event_free (event);

	if (device != NULL)
	{
		GdkWindow *win = gtk_widget_get_window (widget);
		//this func returns NULL, but that's irrelevant, contrary to implication of API doc
		gdk_window_get_device_position (win, device, x, y, NULL); //accesses X11
		return TRUE;
	}
	//in case upstream checks these
	if (x != NULL)
		*x = 0;
	if (y != NULL)
		*y = 0;
	return FALSE;
}
#endif
/**
@brief emit beep sound
@return
*/
void e2_utils_beep (void)
{
	GdkDisplay *display =
		gdk_display_manager_get_default_display (gdk_display_manager_get());
	gdk_display_beep (display);
}
/**
@brief check whether more than 1 item is selected
@param srclist glist of selected items
@return TRUE if more than 1 is selected
*/
gboolean e2_utils_multi_src (GList *srclist)
{
	gint ctr=0;
	for (; srclist != NULL ; srclist = srclist->next)
	{
		ctr++;
		if (ctr > 1) break;
	}
	return (ctr > 1);
}
/**
@brief block all relevant signals to a thread
Posix doesn't specify which thread receives signals. So this func is generally
called inside newly-created threads to prevent signals (esp. SIGCHILD etc for
running commands) being delivered to the wrong thread.
@return
*/
void e2_utils_block_thread_signals (void)
{
	sigset_t set;
	sigfillset (&set);	//block all allowed signals
//	sigemptyset (&set);	//block SIGCHILD signals
//	sigaddset (&set, SIGCHLD);
	//except faults: when blocked, the kernel kills the process without running
	//any handler (crash reporters, sanitizers or debuggers)
	sigdelset (&set, SIGSEGV);
	sigdelset (&set, SIGBUS);
	sigdelset (&set, SIGFPE);
	sigdelset (&set, SIGILL);
	pthread_sigmask (SIG_BLOCK, &set, NULL);
}
/**
@brief get char (if any) used as mnemonic in translated @a label
@param label translated, UTF8-compatible string which may include an '_'
		indicating the following char is a mnemonic
@return lower-case char, if there's a mnemonic, otherwise (gunichar)0
*/
gunichar e2_utils_get_mnemonic_char (const gchar *label)
{
	gunichar c;
	const gchar *uscore = strchr (label, '_');
	if (uscore == NULL)
		c = (gunichar)'\0';
	else
	{
		uscore++;
		if (*uscore != '\0')
		{
			c = g_utf8_get_char_validated (uscore, -1);
			if (c == (gunichar)-1 || c == (gunichar)-2)
				c = (gunichar)'\0';
			else
				c = g_unichar_tolower (c);
		}
		else
			c = (gunichar)'\0';
	}
	return c;
}
/**
@brief get gdk key code which matches the char (if any) used as mnemonic in translated @a label
@param label translated, utf8-compatible string which may include an '_'
		indicating the following char is a mnemonic
@return gdk keycode, if there's a mnemonic, otherwise 0
*/
guint e2_utils_get_mnemonic_keycode (gchar *label)
{
	gunichar c = e2_utils_get_mnemonic_char (label);
	guint retval = (c == (gunichar)'\0') ? 0 : gdk_unicode_to_keyval (c);
	return retval;
}
#ifndef USE_GTK2_10
/**
@brief check whether @a event is for a modifier-key
@param event Gdk event data struct

@return TRUE for a modifier key
*/
gboolean e2_utils_key_is_modifier (GdkEventKey *event)
{
	//FIXME do this better
	switch (event->keyval)
	{
		case GDK_Shift_L:
		case GDK_Shift_R:
		case GDK_Control_L:
		case GDK_Control_R:
		case GDK_Alt_L:
		case GDK_Alt_R:
		case GDK_Meta_L:
		case GDK_Meta_R:
		case GDK_Super_L:
		case GDK_Super_R:
		case GDK_Hyper_L:
		case GDK_Hyper_R:
		case GDK_Kana_Shift:
		case GDK_Eisu_Shift:
			return TRUE;
		default:
			return FALSE;
	}
}
#endif
/**
@brief generic key-press/release callback

@param widget UNUSED the focused widget when the key was pressed or released
@param event pointer to event data struct
@param user_data UNUSED data specified when callback was connected

@return FALSE always
*/
gboolean e2_utils_key_translate_cb (GtkWidget *widget, GdkEventKey *event,
	gpointer user_data)
{
	printd (DEBUG, "e2_utils_key_translate_cb, key: %u widget: %x", event->keyval, widget);
//	CLOSEBGL
	e2_utils_translate_key_event (event);
//	OPENBGL
	return FALSE;
}
/**
@brief compare-function for hash table
@param a pointerised keycode to compare
@param b pointerised keycode to compare

@return TRUE if @a equals @b
*/
static gboolean _e2_utils_match_translate_keys (gpointer a, gpointer b)
{
	return (a == b);
}
/**
@brief setup key-translation hash-tables
@a native is commonly TRUE, @a local is commonly FALSE
Totally wasteful, but not fatal, if both @a native and @a local are FALSE
@param native TRUE to [re]create the 'native-to-localised' table
@param local TRUE to [re]create the 'local-to-native' table
@return
*/
void e2_utils_translate_keys (gboolean native, gboolean local)
{
	guint i;
	gchar asciistr[2];
	gunichar unistr[2];
	const gchar *translated;
	gchar *freeme = NULL;

	if (native)
	{
		if (G_UNLIKELY(app.keysnative != NULL))
			g_hash_table_destroy (app.keysnative);
		app.keysnative = g_hash_table_new_full (g_direct_hash,
			(GEqualFunc)_e2_utils_match_translate_keys,	NULL, NULL);
	}
	if (local)
	{
		if (G_UNLIKELY(app.keyslocal != NULL))
			g_hash_table_destroy (app.keyslocal);
		app.keyslocal = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
	}

	/* Note for translators - key shortcut translations
	   At runtime, keybinding strings for alphabetic keys like "a" or
	   "<Control>z" are interrogated and the letter is replaced by the
	   _same-position_ letter from a translated UTF-8 string corresponding
	   to "KEYS_abcdefghijklmnopqrstuvwxyz". Any specified modifier(s) e.g.
	   "<Control><Alt>" are unchanged by this translation process.
	   All letters in the translated string are lower-case. The translated
	   string need not have a 'prefix' before its 1st letter, but if it does,
	   the prefix must have a single '_' to indicate the start of the actual
	   letters. It may be appropriate to pad the translated string, to align
	   the position of replacement letters with corresponding originals. In
	   that case, and if there's no suitable alternative key, insert the
	   english letter unchanged, or (more explicit) '\001' (without the quotes),
	   for each padded position. The translated string need not have all 26
	   replacements, but must have one (letter or padder) for each position
	   up to the last one to be handled i.e. no intermediate gaps.
	*/
	const gchar *newkeys = _("KEYS_abcdefghijklmnopqrstuvwxyz");
	if (newkeys == NULL || !strcmp (newkeys, "KEYS_abcdefghijklmnopqrstuvwxyz"))
		return;

	if (g_utf8_validate (newkeys, -1, &translated))
	{
		translated = strchr (newkeys, '_');
		if (translated != NULL)
			translated++;
		else
			translated = newkeys;
	}
	else	//use as much of the string as possible
	{
		//FIXME warn user
		printd (WARN, "Encoding error in keybindings translation template");
		const gchar *s = memchr (newkeys, '_', translated - newkeys);
		if (s != NULL && ++s < translated)
		{
			freeme = g_strndup (s, translated - s);
			translated = (const gchar *)freeme;
		}
		else
			return;	//can't decide whether any of the string is relevant
	}

	asciistr[1] = '\0';
	unistr[1] = '\0';

	for (i = 0; i < 26; i++)
	{
		if (*translated != '\0')
		{
			unistr[0] = g_unichar_tolower (g_utf8_get_char (translated));
			gchar *converted = g_ucs4_to_utf8 (unistr, 1, NULL, NULL, NULL);

			if (converted != NULL)
			{
				asciistr[0] = 'a' + i;
				if (strcmp (asciistr, converted))
				{
					guint keycode;
					gtk_accelerator_parse (converted, &keycode, NULL);
					if (keycode != 0)
					{
						if (native)
							g_hash_table_insert (app.keysnative,
								GUINT_TO_POINTER(keycode), GUINT_TO_POINTER(GDK_a + i));
						if (local)
							g_hash_table_insert (app.keyslocal,
								g_strdup(asciistr), converted);
					}
					else
						g_free (converted);
				}
				else
					g_free (converted);
			}

			translated = g_utf8_next_char(translated);
		}
		else
			break;
	}
	if (freeme != NULL)
		g_free (freeme);
}
/**
@brief set event data to 'vanilla' mod-key-data if appropriate
@param event pointer to key-event data

@return
*/
void e2_utils_translate_key_event (GdkEventKey *event)
{
	if (event->length > 0 //0 length is probably a mod key, but in any event, not translatable
		&& (event->state & E2_MODIFIER_MASK & ~GDK_SHIFT_MASK))
	{
		guint asciicode = GPOINTER_TO_UINT (g_hash_table_lookup (app.keysnative,
			GUINT_TO_POINTER (event->keyval)));
		if (asciicode != 0)
		{
			gchar str[2] = { 0, 0 };
			event->keyval = asciicode;
			event->length = 1;
			str[0] = 'a' + (asciicode - GDK_a);
			g_free (event->string);
			event->string = g_strdup (str);
			//CHECKME what about hardware code ?
			printd (DEBUG, "e2_utils_translate_key_event, new key %s", str);
		}
	}
}
/**
@brief generic button-press callback
This logs event data to use when processing related button-event(s) e.g. releases,
to allow matching of events from multiple pointers.
This does not need to be called for all press-events. It may be called directtly
e.g. from inside another cb.
@param widget UNUSED object where button-press occurred
@param event Gdk event data struct
@param user_data UNUSED pointer to callback data

@return FALSE
*/
gboolean e2_utils_generic_press_cb (GtkWidget *widget, GdkEventButton *event,
	gpointer user_data)
{
	//not interested in multi-press events
	if (event->type == GDK_BUTTON_PRESS)
	{
		E2_BtnEvent *data = ALLOCATE (E2_BtnEvent);
		CHECKALLOCATEDWARN (data, return FALSE);

		data->button = event->button;
		data->x_root = event->x_root;
		data->y_root = event->y_root;
		//get data for click-vs-drag checks - CHECKME could do this less-often ?
		GtkSettings* defs = gtk_settings_get_default ();
		g_object_get (G_OBJECT (defs), "gtk-dnd-drag-threshold",
			&data->drag_threshold, NULL);
//		NEEDCLOSEBGL
#ifdef USE_GTK2_22
		data->device_name = g_strdup (gdk_device_get_name (event->device));
#else
		data->device_name = g_strdup (event->device->name);
#endif
//		NEEDOPENBGL
		press_events = g_list_prepend (press_events, data);
	}

	return FALSE;
}
/**
@brief queue a fake event to trigger UI update e.g. popup of any pending blocked-dialog
BGL may be open or closed
*/
void e2_utils_fake_event (void)
{
	CLOSEBGL
	//CHECKME can GDK_VISIBILITY_NOTIFY event work ? window needs corresponding mask ?
	GdkEvent *event = gdk_event_new (GDK_BUTTON_PRESS); //GDK_VISIBILITY_NOTIFY);
	event->any.window =
#ifdef USE_GTK2_14
		gtk_widget_get_window (app.main_window);
#else
		app.main_window->window;
#endif
//	event->any.send_event = 1;
	event->button.button = 0;
	event->button.state = 0;
//	event->visibility.state = GDK_VISIBILITY_PARTIAL;
	gtk_widget_event (app.main_window, event);
	event->any.window = NULL; //prevent destruction of the 'real' event window during cleanup
	gdk_event_free (event);
	OPENBGL
}
/* *
@brief generic button-release callback
This checks the listed press-events to reconcile events from multiple pointers.
This may also be called directtly from inside another cb.
@param widget UNUSED object where button-release occurred
@param event Gdk event data struct
@param user_data UNUSED pointer to callback data

@return FALSE
*/
/*UNUSED
gboolean e2_utils_generic_release_cb (GtkWidget *widget, GdkEventButton *event,
	gpointer user_data)
{
	if (event->type == GDK_BUTTON_RELEASE)
	{
		GList *member;
		CLOSEBGL
		for (member = press_events; member != NULL; member = member->next)
		{
			E2_BtnEvent *data = (E2_BtnEvent *)member->data;
			gboolean match = (data->button == event->button &&
			((data->device_name == NULL && event->device->name == NULL)
			  || !strcmp (data->device_name, event->device->name)));
			if (match)
			{
				press_events = g_list_remove (press_events, data);
				g_free (data->device_name);
				DEALLOCATE (E2_BtnEvent, data);
				break;
			}
		}
		OPENBGL
	}
	return FALSE;
}
*/
/**
@brief generic mouse-drag check, following a button-release
This checks the listed press-events to reconcile events from multiple pointers.
@param event Gdk event data struct

@return 0 if no matching event, 1 if matched but no drag, 2 if the event occurred
	sufficiently far from the corresponding press event
*/
gint e2_utils_check_drag (GdkEventButton *event)
{
	gint drag = 0;
	if (event->type == GDK_BUTTON_RELEASE)
	{
		GList *member;
		for (member = press_events; member != NULL; member = member->next)
		{
			gboolean match;
			E2_BtnEvent *data = (E2_BtnEvent *)member->data;
#ifdef USE_GTK2_22
			if (data->button == event->button)
			{
				const gchar *devname = gdk_device_get_name (event->device);
				match = (g_strcmp0 (data->device_name, devname) == 0);
			}
			else
				match = FALSE;
#else
			match = (data->button == event->button &&
				g_strcmp0 (data->device_name, event->device->name) == 0);
#endif
			if (match)
			{
				drag =
					(ABS (event->x_root - data->x_root) > data->drag_threshold ||
					 ABS (event->y_root - data->y_root) > data->drag_threshold) ?
					2:1;
				press_events = g_list_remove (press_events, data);
				g_free (data->device_name);
				DEALLOCATE (E2_BtnEvent, data);
				break;
			}
		}
	}
	return drag;
}
/**
@brief generic check, following a button-release
This checks the listed press-events to reconcile events from multiple pointers.
@param event Gdk event data struct

@return TRUE if matching press-event was fount
*/
gboolean e2_utils_check_release (GdkEventButton *event)
{
	gboolean match = FALSE;
	if (event->type == GDK_BUTTON_RELEASE)
	{
		GList *member;
		for (member = press_events; member != NULL; member = member->next)
		{
			E2_BtnEvent *data = (E2_BtnEvent *)member->data;
#ifdef USE_GTK2_22
			if (data->button == event->button)
			{
				const gchar *devname = gdk_device_get_name (event->device);
				match = (g_strcmp0 (data->device_name, devname) == 0);
			}
			else
				match = FALSE;
#else
			match = (data->button == event->button &&
				g_strcmp0 (data->device_name, event->device->name) == 0);
#endif
			if (match)
			{
				press_events = g_list_remove (press_events, data);
				g_free (data->device_name);
				DEALLOCATE (E2_BtnEvent, data);
				break;
			}
		}
	}
	return match;
}
