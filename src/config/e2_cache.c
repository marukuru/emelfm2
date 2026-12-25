/* $Id: e2_cache.c 2828 2013-10-23 07:54:48Z tpgww $

Copyright (C) 2004-2017 tooar <tooar@emelfm2.net>
Copyright (C) 2004 Florian Zaehringer (flo.zaehringer@web.de)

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
@file src/config/e2_cache.c
@brief cache system

This file contains functions for e2's cache system: eg. to register
and unregister caches, and to write and read them to/from disk.
Custom-icon cacheing is handled here. We do not use GtkIconFactory etc as that's
mainly designed for "fixed" UI and is too much hassle to work with emelFM2
runtime-configuration
*/
/**
\page cache cacheing of emelFM2 runtime data

ToDo description of how cacheing works
*/

#include "e2_cache.h"
#include <string.h>
#include "e2_fs.h"
#include "e2_task.h"

static gchar *default_cache_file;
static GList *cache_list;
static GList *unknown_list;

  /*****************/
 /***** utils *****/
/*****************/

/**
@brief check whether the name member of @a cache_element matches @a name
@param cache_element struct with member to compare
@param name name string to compare
@return 0 if @a cache_element matches
*/
static gint _e2_cache_str_compare (E2_Cache *cache_element, const gchar *name)
{
	return strcmp (name, cache_element->name);
}
/**
@brief check whether the data for @a cache are a list of strings
Applies to items in unknown_list, all others there have a single string
@param cache pointer to cache data struct
@return TRUE if so
*/
static gboolean _e2_cache_is_list (E2_Cache *cache)
{
	return (cache->type == E2_CACHE_TYPE_LIST || cache->type == E2_CACHE_TYPE_STORE);
}
/**
@brief clean an item which has been removed from unknown_list
@param cache pointer to cache data struct
@return
*/
static void _e2_cache_free_unknown (E2_Cache *cache)
{
	if (_e2_cache_is_list (cache))
	{
		GList *list = (GList *) cache->data;
		e2_list_free_with_data (&list);
	}
	else
		g_free (cache->data);
	g_free (cache->name);
	DEALLOCATE (E2_Cache, cache);
}
/**
@brief create data struct for registration of cache item @a name
If the unknown_list has an item with that name, it's removed from there
@param cache store for the new data struct, which is without any data
@param name identifier string used in cache list
@param type enumerator for the type of data to be registered
@return the newly-allocated string, or the list, belonging to the unknown item,
 or NULL if there's no such item, or it has the wrong type
*/
static gpointer _e2_cache_new (E2_Cache **cache, const gchar *name, E2_CacheType type)
{
	gpointer data = NULL;
	E2_Cache *new = ALLOCATE0 (E2_Cache);	//FIXME no deallocation of any caches
	CHECKALLOCATEDFATAL (new)
	new->type = type;
	new->name = g_strdup (name);
	*cache = new;
	GList *found = g_list_find_custom (unknown_list, name,
		(GCompareFunc) _e2_cache_str_compare);
	if (found == NULL)
		printd (DEBUG, "cache '%s' not found, using default", name);
	else
	{
		E2_Cache *unknown = found->data;
		if (_e2_cache_is_list (unknown) == _e2_cache_is_list (new))
		{
			printd (DEBUG, "cache '%s' found", name);
			data = (gpointer) unknown->data;
			unknown->data = NULL;
		}
		else
			printd (WARN, "cache '%s' has wrong type of data", name);
		unknown_list = g_list_delete_link (unknown_list, found);
		_e2_cache_free_unknown (unknown);
	}
	return data;
}
/**
@brief get integer value of the string for an unknown item
@param name identifier string used in cache list
@param str newly-allocated string which is freed here, or NULL
@param def default value to use if there's no valid string
@return the value
*/
static gint64 _e2_cache_parse_integer (const gchar *name, gchar *str, gint64 def)
{
	gint64 value = def;
	if (str != NULL)
	{
		gchar *end;
		value = g_ascii_strtoll (str, &end, 10);
		if (end == str)
		{
			printd (WARN, "cache '%s' data conversion failed from '%s", name, str);
			value = def;
		}
		g_free (str);
	}
	return value;
}
/**
@brief write a string item to the cache file
@param f pointer to stream for the file
@param name identifier string used in cache list
@param value the string, or NULL
@return FALSE upon error
*/
static gboolean _e2_cache_write_string (E2_FILE *f, const gchar *name,
	const gchar *value)
{
	//anything after a line-break, which may be in the name of a directory,
	//would be taken for some other item when the file is read
	gint len = (value == NULL) ? 0 : strcspn (value, "\r\n");
	//and this for the start of a list
	if (len > 0 && value[len-1] == '<' && (len == 1 || value[len-2] == '='))
		len = 0;
	return (e2_fs_file_write (f, "%s=%.*s\n", name, len, (len > 0) ? value : "") >= 0);
}
/**
@brief write a list of strings to the cache file
@param f pointer to stream for the file
@param name identifier string used in cache list
@param list the list, NULL data are ignored
@return FALSE upon error
*/
static gboolean _e2_cache_write_list (E2_FILE *f, const gchar *name, GList *list)
{
	if (e2_fs_file_write (f, "%s=<\n", name) < 0)
		return FALSE;
	for (; list != NULL; list = list->next)
	{
		const gchar *item = (const gchar *) list->data;
		if (item == NULL)
			continue;
		gint res;
		if (strpbrk (item, "\r\n") != NULL
			|| (item[0] == '\\' && (item[1] == '>' || item[1] == '=')))
		{	//not a single line, or it seems to be already escaped
			gchar *escaped = g_strescape (item, NULL);
			res = e2_fs_file_write (f, "\\=%s\n", escaped);
			g_free (escaped);
		}
		else	//escape anything that would seem like the end of the list
			res = e2_fs_file_write (f, "%s%s\n", (item[0] == '>') ? "\\" : "", item);
		if (res < 0)
			return FALSE;
	}
	return (e2_fs_file_write (f, ">\n") >= 0);
}

  /******************/
 /***** public *****/
/******************/

/**
@brief check whether cache entry @a name exists
@param name cache identifier string
@return TRUE if cache item exists in cache_list or unknown_list
*/
gboolean e2_cache_check (gchar *name)
{
	GList *found = g_list_find_custom (cache_list, name,
		(GCompareFunc) _e2_cache_str_compare);
	if (found != NULL)
		return TRUE;
	else
	{
		found = g_list_find_custom (unknown_list, name,
			(GCompareFunc) _e2_cache_str_compare);
		if (found != NULL)
			return TRUE;
	}
	return FALSE;
}
/**
@brief set integer parameter from cache or default
@param name identifier string used in cache list
@param value pointer to store for cached value, if any, or @a def
@param def default value to use if none found in cache
@return
*/
void e2_cache_int_register (gchar *name, gint *value, gint def)
{
	E2_Cache *cache;
	gchar *str;
	GList *found = g_list_find_custom (cache_list, name,
		(GCompareFunc) _e2_cache_str_compare);
	if (found != NULL)
	{
		printd (DEBUG, "re-register int cache '%s'", name);
		return;
	}
	//first-time processing
	str = (gchar *) _e2_cache_new (&cache, name, E2_CACHE_TYPE_INT);
	*value = (gint) _e2_cache_parse_integer (name, str, def);
	cache->data = (gpointer) value;
	cache_list = g_list_append (cache_list, cache);
}
/**
@brief set 64-bit integer parameter from cache or default
This is for sizes of files, which can be too large for a gint
@param name identifier string used in cache list
@param value pointer to store for cached value, if any, or @a def
@param def default value to use if none found in cache
@return
*/
void e2_cache_int64_register (gchar *name, gint64 *value, gint64 def)
{
	E2_Cache *cache;
	gchar *str;
	GList *found = g_list_find_custom (cache_list, name,
		(GCompareFunc) _e2_cache_str_compare);
	if (found != NULL)
	{
		printd (DEBUG, "re-register 64-bit int cache '%s'", name);
		return;
	}
	//first-time processing
	str = (gchar *) _e2_cache_new (&cache, name, E2_CACHE_TYPE_LONG);
	*value = _e2_cache_parse_integer (name, str, def);
	cache->data = (gpointer) value;
	cache_list = g_list_append (cache_list, cache);
}
/**
@brief set time parameter from cache or default
This function needed as we cannot determine at compile-time
how big a time_t is
@param name identifier string used in cache list
@param value pointer to store for cached value, if any, or @a def
@param def default value to use if none found in cache
@return
*/
void e2_cache_time_register (gchar *name, time_t *value, time_t def)
{
	E2_Cache *cache;
	gchar *str;
	GList *found = g_list_find_custom (cache_list, name,
		(GCompareFunc) _e2_cache_str_compare);
	if (found != NULL)
	{
		printd (DEBUG, "re-register time cache '%s'", name);
		return;
	}
	//first-time processing
	str = (gchar *) _e2_cache_new (&cache, name, E2_CACHE_TYPE_TIME);
	*value = (time_t) _e2_cache_parse_integer (name, str, def);
	cache->data = (gpointer) value;
	cache_list = g_list_append (cache_list, cache);
}
/**
@brief set double parameter from cache or default
@param name identifier string used in cache list
@param value pointer to store for cached value, if any, or @a def
@param def default value to use if none found in cache
@return
*/
void e2_cache_double_register (gchar *name, gdouble *value, gdouble def)
{
	E2_Cache *cache;
	gchar *str;
	GList *found = g_list_find_custom (cache_list, name,
		(GCompareFunc) _e2_cache_str_compare);
	if (found != NULL)
	{
		printd (DEBUG, "re-register double cache '%s'", name);
		return;
	}
	str = (gchar *) _e2_cache_new (&cache, name, E2_CACHE_TYPE_DOUBLE);
	*value = def;
	if (str != NULL)
	{
		gchar *end;
		gdouble cached = g_ascii_strtod (str, &end);
		if (end != str)
			*value = cached;
		else
			printd (WARN, "double cache '%s' data conversion failed from '%s", name, str);
		g_free (str);
	}
	cache->data = (gpointer *) value;
	cache_list = g_list_append (cache_list, cache);
}
/**
@brief set string parameter from cache or default
@param name identifier string used in cache list
@param str pointer to store for cached value, if any, or @a def
@param def default value to use if none found in cache
@return
*/
void e2_cache_str_register (gchar *name, gchar **str, gchar *def)
{
	E2_Cache *cache;
	GList *found = g_list_find_custom (cache_list, name,
		(GCompareFunc) _e2_cache_str_compare);
	if (found != NULL)
	{
		printd (DEBUG, "re-register string cache '%s'", name);
		return;
	}
	*str = (gchar *) _e2_cache_new (&cache, name, E2_CACHE_TYPE_STR);
	if (*str == NULL)
		*str = g_strdup (def);
	cache->data = (gpointer *) str;
	cache_list = g_list_append (cache_list, cache);
}
/**
@brief setup liststore or treestore with data from cache, or empty
The element will be created if it does not exist
Unlike other cache-register functions, this does not expect an argument
which is the default to use when no matching cache is found.
@a preparefunc must be void preparefunc (gpointer *, GList *), set @a store,
and convert a list of rowstrings (possibly NULL), to data in that store.
@a syncfunc must be void syncfunc (gpointer*) and convert store data from
store *pointer to a GList of rowstrings, then set *pointer to address of that
list
As for lists, the value of the store pointer may be altered after cacheing, as
the address of that pointer is remembered and used
@param name identifier string used in cache file
@param store address to save pointer of liststore (or treestore?) holding any ached data
@param fillfunc function which creates store and adds any cached data
@param syncfunc function which converts store data to a list ready for cacheing, or NULL
@param syncdata data to be provided as second argument to @a syncfunc

@return
*/
void e2_cache_store_register (gchar *name, gpointer *store,
	void (*fillfunc) (gpointer*, GList*), GList*(*syncfunc) (gpointer, gpointer),
	gpointer syncdata)
{
	//any cached data will be a list. Try to get that
	GList *rowdata = NULL;	//not set when the cache is already registered
	E2_Cache *cache = e2_cache_list_register (name, &rowdata);

//	void (*func) (gpointer*, GList*) = fillfunc;
//	(*func) (store, rowdata);
	fillfunc (store, rowdata);

	e2_list_free_with_data (&rowdata);	//data stored, this now redundant
	//adjust parameters to suit subsequent cacheing
	cache->type = E2_CACHE_TYPE_STORE;
	cache->data = store;
	cache->sync_func = syncfunc;
	cache->sync_data = syncdata;
}
/**
@brief get data-list element corresponding to @a name from the cache list
The element will be created if it does not exist
Unlike other cache-register functions, this does not expect an argument
which is the default to use when no matching cache is found. Instead, it
sets the list pointer to NULL (the usual default is an empty list).
This approach minimises irrelevant creation of default lists.
Non-empty defaults need to be set after this function is called.
Cache data is the address of the store pointer, NOT the value of that pointer,
So @a list needs to be a known/constant address while the cache data is in
use, and any transient cache list needs to be un-registered before that
list's address is abandoned
@param name identifier string used in cache file
@param list pointer to list to store the cached values
@return pointer to the cache data struct, or NULL if error occurred
*/
E2_Cache *e2_cache_list_register (gchar *name, GList **list)
{
	E2_Cache *cache;
	GList *found = g_list_find_custom (cache_list, name,
		(GCompareFunc) _e2_cache_str_compare);
	if (found != NULL)
	{
		printd (DEBUG, "re-register list cache '%s'", name);
		cache = found->data;
		return cache;
	}
	*list = (GList *) _e2_cache_new (&cache, name, E2_CACHE_TYPE_LIST);
	cache->data = (gpointer *) list;
	cache_list = g_list_append (cache_list, cache);
	return cache;
}
/**
@brief register a cached array of integers
@param name identifier string used in cache list
@param size the number of elements in the array
@param values pointer to store for array of cached values, if any, or @a defs
@param defs array of default values to use if any are mission from cache
@return
*/
void e2_cache_array_register (gchar *name, guint size, gint *values, gint *defs)
{
	E2_Cache *cache;
	gchar *str;
	GList *found = g_list_find_custom (cache_list, name,
		(GCompareFunc) _e2_cache_str_compare);
	if (found != NULL)
	{
		printd (DEBUG, "re-register array cache '%s'", name);
		return;
	}
	//first-time processing
	str = (gchar *) _e2_cache_new (&cache, name, E2_CACHE_TYPE_ARRAY);
	memmove (values, defs, size * sizeof (gint));	//these may be the same
	if (str != NULL)
	{
		gchar **split = g_strsplit (str, ",", -1);
		if (g_strv_length (split) == size)
		{
			guint i;
			for (i = 0 ; i < size ; i++)
			{
				gchar *end;
				gint64 cached = g_ascii_strtoll (split[i], &end, 10);
				if (end != split[i])
					values[i] = (gint) cached;
				else
					printd (WARN, "array cache '%s' data conversion failed from '%s", name, split[i]);
			}
		}
		else
			printd (WARN, "array cache '%s' wrong no. of value(s)", name);
		g_strfreev (split);
		g_free (str);
	}
	cache->data = (gpointer) values;
	cache->sync_data = GINT_TO_POINTER (size);
	cache_list = g_list_append (cache_list, cache);
	return;
}
#ifdef E2_VFS
/**
@brief helper func to recursively walk a list/tree store and convert all its
contents to strings
CHECKME is there another func that does this already e.g. for config backup
*/
static void _e2_cache_store_walk (GtkTreeModel *model, GtkTreeIter *iter, gint level, GList **stringlist)
{
	gchar *rowstring;
	GtkTreeIter child;
	do
	{
#ifdef E2_VFSTMP
//e2_tree_row_to_string() is currently parked in the vfs plugin
//		rowstring = e2_tree_row_to_string (model, &iter, -1, level);
#endif
		rowstring = g_strdup ("FIXME");
		*stringlist = g_list_append (*stringlist, rowstring);
		if (gtk_tree_model_iter_children (model, &child, iter))
			_e2_cache_store_walk (model, &child, level+1, stringlist);
	} while (gtk_tree_model_iter_next (model, iter));
}
#endif
/**
@brief remove an item from the cache list, and park in the unknown list
All data is copied. Any cleanup should be done by the caller, using a saved
pointer to the original cache->data (because that is changed here)
@param name identifier string used in cache list
@return
*/
void e2_cache_unregister (gchar *name)
{
	GList *found = g_list_find_custom (cache_list, name,
		(GCompareFunc) _e2_cache_str_compare);
	if (found == NULL)
	{
		printd (WARN, "trying to unregister cache '%s' which doesn't exist", name);
		return;
	}
	cache_list = g_list_remove_link (cache_list, found);
	unknown_list = g_list_concat (unknown_list, found);
	E2_Cache *cache = found->data;
	//revert cache data to cache-file string form
	switch (cache->type)
	{
		case E2_CACHE_TYPE_BOOL:
			cache->data = (gpointer) g_strdup ((*cache->data) ? "true" : "false");
			break;
		case E2_CACHE_TYPE_INT:
			cache->data = (gpointer) g_strdup_printf ("%d", *((gint *)cache->data));
			break;
		case E2_CACHE_TYPE_LONG:
			cache->data = (gpointer) g_strdup_printf ("%" G_GINT64_FORMAT,
				*((gint64 *)cache->data));
			break;
		case E2_CACHE_TYPE_TIME:
			//time_t may be int or long int
			cache->data = (gpointer) g_strdup_printf ("%" G_GINT64_FORMAT,
				(gint64) *((time_t *)cache->data));
			break;
		case E2_CACHE_TYPE_DOUBLE:
			cache->data = (gpointer) g_strdup_printf ("%f", *((gdouble *)cache->data));
			break;
		case E2_CACHE_TYPE_STR:
			//copy this, in case original cleared
			cache->data = (gpointer) g_strdup (*(gchar **) cache->data);
			break;
#ifdef E2_VFS
//sofar, only cached store is for vfs data
		case E2_CACHE_TYPE_STORE:
			if (*(gpointer *)cache->data == NULL)	//make sure store still exists
				break;
			GList *stringlist;
			if (cache->sync_func != NULL)
			{	//custom conversion to list for backup
				GList* (*func) (gpointer, gpointer) = cache->sync_func;
				stringlist = func (*(gpointer *)cache->data, cache->sync_data);
			}
			else
			{
				stringlist = NULL;
				GtkTreeIter iter;
				GtkTreeModel *model = GTK_TREE_MODEL ((GtkListStore *)*cache->data);
				if (gtk_tree_model_get_iter_first (model, &iter))
					_e2_cache_store_walk (model, &iter, 0, &stringlist);
			}
			cache->data = (gpointer) stringlist; //backup records list start, not a pointer address
			break;
#endif
		case E2_CACHE_TYPE_LIST:
			if (cache->sync_func != NULL)
			{
				void (*func) (gpointer) = cache->sync_func;
				func (cache->sync_data);
			}
#ifndef E2_VFS
			GList *
#endif
			stringlist = NULL;
			if (cache->data != NULL && *cache->data != NULL)
			{
				//just steal the existing list
				stringlist = (GList *) *cache->data;
				*cache->data = NULL;	//no further use elsewhere
			}
			cache->data = (gpointer) stringlist;
			break;
		case E2_CACHE_TYPE_ARRAY:
			if (cache->sync_func != NULL)
			{
				void (*func) (gpointer) = cache->sync_func;
				func (cache->sync_data);
			}
			GString *merged = g_string_new ("");
			gint *values = (gint *) cache->data;
			gint i, j = GPOINTER_TO_INT (cache->sync_data);
			if (j > 0)
				g_string_append_printf (merged,"%d", *values++);
			for (i = 1 ; i < j ; i++)
				g_string_append_printf (merged,",%d", *values++);

			cache->data = (gpointer) merged->str;
			g_string_free (merged, FALSE);
			break;
//		case E2_CACHE_TYPE_FLOAT:
//		case E2_CACHE_TYPE_TREE:
		default:
			break;
	}
}
/**
@brief write cache file to disk
File contents are saved in utf-8 encoding, not localised.
Expects BGL to be on/closed
@return
*/
void e2_cache_file_write (void)
{
	if (e2_cl_options.original)
		return;
#ifdef E2_VFS
	VPATH ddata;
	VPATH tdata;
#endif
	gchar *utfpath = g_build_filename
		(e2_cl_options.config_dir, default_cache_file, NULL);
	gchar *local = F_FILENAME_TO_LOCALE (utfpath);
	gchar *tempname = e2_utils_get_tempname (local);
#ifdef E2_VFS
	tdata.path = tempname;
	tdata.spacedata = NULL;
	ddata.path = local;
	ddata.spacedata = NULL;
#endif

	E2_FILE *f = e2_fs_open_writestream (tempname E2_ERR_NONE());

	if (f != NULL)
	{
		printd (DEBUG, "write cache file: %s", utfpath);
		GList *member;
		E2_Cache *cache;

		if (e2_fs_file_write (f,
			//first line is language-independent, for version checking
			"# "PROGNAME" (v "VERSION")\n\n") < 0)
				goto error_handler;
		if (e2_fs_file_write (f,
			_("%sThis file stores runtime configuration data for %s.\n"
			"%sThe file will be overwritten each time %s is shut down.\n\n"),
			 "# ", PROGNAME, "# ", PROGNAME) < 0)
				goto error_handler;
		if (cache_list != NULL)
		{
extern gint real_width;
extern gint real_height;
			//these data need special 'syncing' FIXME use array sync process for this
			e2_fileview_update_col_cachedata ();
			//do not cache current window size in fullscreen mode
			if (app.mainwindow_state & GDK_WINDOW_STATE_FULLSCREEN)
			{
				member = g_list_find_custom (cache_list, "window-width",
					(GCompareFunc) _e2_cache_str_compare);
				if (member != NULL)
				{
					cache = (E2_Cache *)member->data;
					*((gint *)cache->data) = real_width;
				}
				member = g_list_find_custom (cache_list, "window-height",
					(GCompareFunc) _e2_cache_str_compare);
				if (member != NULL)
				{
					cache = (E2_Cache *)member->data;
					*((gint *)cache->data) = real_height;
				}
			}

			for (member = cache_list; member != NULL; member = member->next)
			{
				cache = member->data;
				switch (cache->type)
				{
					case E2_CACHE_TYPE_BOOL:
						if (e2_fs_file_write (f, "%s=%s\n", cache->name,
							*cache->data ? "true" : "false") < 0)
								goto error_handler;
						break;
					case E2_CACHE_TYPE_INT:
						if (e2_fs_file_write (f, "%s=%d\n", cache->name, *((gint *)cache->data)) < 0)
							goto error_handler;
						break;
					case E2_CACHE_TYPE_LONG:
						if (e2_fs_file_write (f, "%s=%" G_GINT64_FORMAT "\n", cache->name,
							*((gint64 *)cache->data)) < 0)
							goto error_handler;
						break;
					case E2_CACHE_TYPE_TIME:
						//time_t may be int or long int
						if (e2_fs_file_write (f, "%s=%" G_GINT64_FORMAT "\n", cache->name,
							(gint64) *((time_t *)cache->data)) < 0)
							goto error_handler;
						break;
					case E2_CACHE_TYPE_DOUBLE:
						{
						gchar doubl[G_ASCII_DTOSTR_BUF_SIZE];
						g_ascii_dtostr (doubl, G_ASCII_DTOSTR_BUF_SIZE, *((gdouble *)cache->data));
						if (e2_fs_file_write (f, "%s=%s\n", cache->name, doubl) < 0)
							goto error_handler;
						}
						break;
					case E2_CACHE_TYPE_STR:
						if (!_e2_cache_write_string (f, cache->name, (gchar *) *cache->data))
							goto error_handler;
						break;
#ifdef E2_VFS
//sofar, only cached store is for vfs data
					case E2_CACHE_TYPE_STORE:
						if (*(gpointer *)cache->data != NULL)	//make sure store still exists
						{
							GList *stringlist;
							if (cache->sync_func != NULL)
							{	//custom conversion to list for backup
								GList* (*fun) (gpointer, gpointer) = cache->sync_func;
								stringlist = fun (*(gpointer *)cache->data, cache->sync_data);
							}
							else
							{
								stringlist = NULL;
								GtkTreeIter iter;
								GtkTreeModel *model = GTK_TREE_MODEL ((GtkListStore *)*cache->data);
								if (gtk_tree_model_get_iter_first (model, &iter))
									_e2_cache_store_walk (model, &iter, 0, &stringlist);
							}
							if (stringlist != NULL
								&& !_e2_cache_write_list (f, cache->name, stringlist))
									goto error_handler;
							//CHECKME = leaks when this is done before session-end ??
						}
						break;
#endif
					case E2_CACHE_TYPE_LIST:
						if (cache->sync_func != NULL)
						{
							void (*fun) (gpointer) = cache->sync_func;
							fun (cache->sync_data);
						}
						if ((cache->data != NULL) && (*cache->data != NULL)
							&& !_e2_cache_write_list (f, cache->name, (GList *) *cache->data))
								goto error_handler;
						//CHECKME = leaks when this is done before session-end ??
						break;
					case E2_CACHE_TYPE_ARRAY:
						if (cache->sync_func != NULL)
						{
							void (*fun) (gpointer) = cache->sync_func;
							fun (cache->sync_data);	//sync_data = size of array
						}
						if (e2_fs_file_write (f, "%s=", cache->name) < 0)
							goto error_handler;
						gint *values = (gint *) cache->data;
						//j = array size - 1 - the last is handled separately
						gint i, j = GPOINTER_TO_INT (cache->sync_data) - 1;
						for (i = 0 ; i < j ; i++)
							if (e2_fs_file_write (f, "%d,", *values++) < 0)
								goto error_handler;
						if (e2_fs_file_write (f, "%d\n", *values) < 0)
							goto error_handler;
						break;
	//				case E2_CACHE_TYPE_FLOAT:
	//				case E2_CACHE_TYPE_TREE:
					default:
						printd (WARN, "don't know how to write '%s' to cache file",
							cache->name);
						break;
				}
			}
		}
		else
			printd (DEBUG, "no caches registered");
		for (member = unknown_list; member != NULL; member = member->next)
		{
			cache = member->data;
			switch (cache->type)
			{
				case E2_CACHE_TYPE_BOOL:
				case E2_CACHE_TYPE_INT:
				case E2_CACHE_TYPE_LONG:
				case E2_CACHE_TYPE_TIME:
				case E2_CACHE_TYPE_DOUBLE:
				case E2_CACHE_TYPE_STR:
				case E2_CACHE_TYPE_ARRAY:
					if (!_e2_cache_write_string (f, cache->name, (gchar *) cache->data))
						goto error_handler;
					break;
				case E2_CACHE_TYPE_LIST:
				case E2_CACHE_TYPE_STORE:
					if (!_e2_cache_write_list (f, cache->name, (GList *) cache->data))
						goto error_handler;
					break;
//				case E2_CACHE_TYPE_FLOAT:
//				case E2_CACHE_TYPE_TREE:
				default:
					printd (WARN, "don't know how to write '%s' to cache file",
						cache->name);
					break;
			}
		}

		//fs rename operation may be not reliably atomic (ext4), and incomplete
		//data must not replace the current ones
		gboolean written = e2_fs_finish_writestream (f);
		f = NULL;
		if (!written)
			goto error_handler;

		OPENBGL	//downstream error messages invoke local mutex management
#ifdef E2_VFS
		e2_fs_chmod (&tdata, 0600 E2_ERR_NONE());
		if (!e2_task_backend_rename (&tdata, &ddata))
			e2_fs_unlink (&tdata E2_ERR_NONE());
#else
		e2_fs_chmod (tempname, 0600 E2_ERR_NONE());
		if (!e2_task_backend_rename (tempname, local))
			e2_fs_unlink (tempname E2_ERR_NONE());
#endif
		CLOSEBGL
		goto cleanup;
	}
	gint error;
error_handler:
	error = errno;
	if (f != NULL)
		e2_fs_close_stream (f);
#ifdef E2_VFS
	e2_fs_unlink (&tdata E2_ERR_NONE());
#else
	e2_fs_unlink (tempname E2_ERR_NONE());
#endif
	gchar *msg = g_strdup_printf (_("Cannot write cache file %s - %s"),
		utfpath, g_strerror (error));	//ok for native-only config file
	e2_output_print_error (msg, TRUE);
cleanup:
	g_free (utfpath);
	F_FREE (local, utfpath);
	g_free (tempname);
}
/**
@brief interpret a line of the cache file
The line content is assumed to be encoded in utf-8
For each new cache-item, an E2_Cache struct is created,
and added to list unknown_list, ready for later use
@param f pointer to the start of the string
@return
*/
static void _e2_cache_read_from_string (gchar *f[])
{
	GList *list = NULL;
	E2_Cache *cache = NULL;	//non-NULL while reading a list

	gint i = 0;
	gchar *line;

	while ((line = f[i++]) != NULL)
	{
		if (cache != NULL)
		{	//list items can have any content, so only its end matters
			if (line[0] == '>')
			{
				cache->data = (gpointer *) g_list_reverse (list);
				unknown_list = g_list_append (unknown_list, cache);
				cache = NULL;
			}
			else if (line[0] != '\0')
			{
				gchar *item;
				if (g_str_has_prefix (line, "\\="))
					item = g_strcompress (line + 2);
				else //cleanup any escaped action-names
					item = g_strdup (g_str_has_prefix (line, "\\>") ? line + 1 : line);
				list = g_list_prepend (list, item);
			}
			continue;
		}

		g_strchomp (line);
		//ignore empty lines and comments
		if (*line == '\0')
			continue;
		if (line[0] == '#')
			continue;
		//list values start with a line like name=<
		gchar *s = strrchr (line, '=');
		if (s != NULL && *(s+1) == '<' && *(s+2) == '\0')
			*s = '\0';
		//deprecated format for list cache data - remove sometime ...
		else if (line[0] == '<')
			line++;
		else
		{
			s = strchr (line, '=');
			if (s != NULL)
			{
				E2_Cache *single = ALLOCATE0 (E2_Cache);
				CHECKALLOCATEDFATAL (single)
				single->name = g_strndup (line, s - line);
				single->data = (gpointer *) g_strdup (s + 1);
				single->type = E2_CACHE_TYPE_STR; //initially, all items assumed to be strings
				unknown_list = g_list_append (unknown_list, single);
			}
			continue;
		}
		list = NULL;
		cache = ALLOCATE0 (E2_Cache);
		CHECKALLOCATEDFATAL (cache)
		cache->name = g_strdup (line);
		cache->type = E2_CACHE_TYPE_LIST;
	}
	if (cache != NULL)
	{	//truncated file, use what's there
		cache->data = (gpointer *) g_list_reverse (list);
		unknown_list = g_list_append (unknown_list, cache);
	}
}
/**
@brief read cache file named @a fn from disk, and process its contents
@param fn name of cache file
@return
*/
static void _e2_cache_file_read (gchar *fn)
{
	//find absolute path to config file
	gchar *filepath = g_build_filename (e2_cl_options.config_dir, fn, NULL);
	gchar *localpath = F_FILENAME_TO_LOCALE (filepath);
#ifdef E2_VFS
	VPATH ddata = { localpath, NULL };	//only local cache file
#endif
	gpointer contents;
	//NOTE any error during this read must not print error message, as
	//config and output data are not yet known
	if (e2_fs_get_file_contents (
#ifdef E2_VFS
		&ddata,
#else
		localpath,
#endif
		&contents, NULL, TRUE E2_ERR_NONE()))
	{
		if (contents != NULL)
		{
			printd (DEBUG, "cache read from file '%s'", filepath);
			gchar **split = g_strsplit ((gchar *)contents, "\n", -1);
			_e2_cache_read_from_string (split);
			g_strfreev (split);
			g_free (contents);	//need free() if file buffer allocated by malloc()
		}
		else
		{
			printd (WARN, "empty cache file '%s'", filepath);
		}
	}
	else
	{
		printd (WARN, "could not open cache file '%s'", filepath);
	}

	g_free (filepath);
	F_FREE (localpath, filepath);
}
/**
@brief initialize the cache

This function will initilize the cache system of e2. It will automatically
be called at startup.
@param config_dir_ready TRUE when config dir found or created

@return
*/
void e2_cache_init (gboolean config_dir_ready)
{
	cache_list = NULL;
	unknown_list = NULL;
	default_cache_file = "cache"; //DO NOT TRANSLATE THIS
	if (config_dir_ready)
		_e2_cache_file_read (default_cache_file);
}
/**
@brief clean cache memory-allocations

@return
*/
void e2_cache_clean (void)
{
	GList *member;
	if (cache_list != NULL)
	{
		for (member = cache_list; member != NULL; member = member->next)
		{
			g_free (((E2_Cache*) member->data)->name);
			DEALLOCATE (E2_Cache, (E2_Cache*) member->data);
		}
		g_list_free (cache_list);
		cache_list = NULL;
	}

	if (unknown_list != NULL)
	{
		for (member = unknown_list; member != NULL; member = member->next)
			_e2_cache_free_unknown ((E2_Cache*) member->data);
		g_list_free (unknown_list);
		unknown_list = NULL;
	}
}
/**
@brief clean one item from cache runtime data
This is used only to cleanup things during a version-upgrade
@param name the key of the item to clear

@return
*/
void e2_cache_clean1 (const gchar *name)
{
	GList *found = g_list_find_custom (cache_list, name,
		(GCompareFunc) _e2_cache_str_compare);
	if (found != NULL)
	{
		//the cached value itself belongs to whatever registered it
		g_free (((E2_Cache*) found->data)->name);
		DEALLOCATE (E2_Cache, (E2_Cache*) found->data);
		cache_list = g_list_delete_link (cache_list, found);
	}
	found = g_list_find_custom (unknown_list, name,
			(GCompareFunc) _e2_cache_str_compare);
	if (found != NULL)
	{
		_e2_cache_free_unknown ((E2_Cache*) found->data);
		unknown_list = g_list_delete_link (unknown_list, found);
	}
}
