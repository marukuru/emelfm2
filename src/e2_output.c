/* $Id: e2_output.c 3077 2015-02-02 22:17:39Z tpgww $

Copyright (C) 2003-2017 tooar <tooar@emelfm2.net>
Portions copyright (C) 2004 Florian Zähringer <flo.zaehringer@web.de>
Portions copyright (C) 1999 Michael Clark.

This file is part of emelFM2, which is free software. You can redistribute it
and/or modify it under the terms of the GNU General Public License as published
by the Free Software Foundation - either version 3, or (at your option) any
later version.

emelFM2 is distributed in the hope that it will be useful, but
WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with emelFM2; see the file GPL. If not, see http://www.gnu.org/licenses.
*/

/**
@file src/e2_output.c
@brief output pane creation and action functions

includes actions related to output contents, but not
to the output visibility
*/
/**
\page output the output pane

ToDo - descibe how this works

\section tabs output pane tabs

ToDo
*/

#include "emelfm2.h"
#include "e2_terminal.h"
#include <string.h>
#include <pthread.h>
#include <ctype.h>
#include "e2_output.h"
#include "e2_dialog.h"
//for pane-text activation
#include "e2_task.h"
#include "e2_filetype.h"
#include "e2_menu.h"
//for selection-save
#include "e2_view_dialog.h"
#ifdef E2_MOUSECUSTOM
# include "e2_mousebinding.h"
#endif
#include "e2_icons.h"

#define E2_PANED_TOLERANCE 10

#ifdef E2_OUTPUTSTYLES
//longest unfinished terminal control-sequence which is kept until more text arrives
# define MAX_SEQUENCE 4096
//bits for font-styles, each is 1 << the terminal code which sets it
# define STYLE_BOLD (1 << 1)
# define STYLE_FAINT (1 << 2)
# define STYLE_ITALIC (1 << 3)
# define STYLE_ULINE (1 << 4)
# define STYLE_BLINK (1 << 5)
# define STYLE_REVERSE (1 << 7)
# define STYLE_HIDDEN (1 << 8)
# define STYLE_STRIKE (1 << 9)

//styling requested by the terminal control-sequences in the messages of a context
typedef struct _E2_OutputStyle
{
	gint fg;	//index of text color, or -1
	gint bg;	//index of background color, or -1
	guint flags;	//STYLE_... bits
	gchar *carryover;	//unfinished control-sequence at the end of the last message, or NULL
} E2_OutputStyle;
#endif

static void _e2_output_copy_cb (GtkMenuItem *menuitem, E2_OutputTabRuntime *rt);
static void _e2_output_edit_cb (GtkMenuItem *menuitem, E2_OutputTabRuntime *rt);
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
static void _e2_output_tabattach_cb (GtkMenuItem *menuitem, E2_OutputTabRuntime *rt);
static void _e2_output_clear_cb (GtkMenuItem *menuitem, E2_OutputTabRuntime *rt);
#endif
static void _e2_output_scrolled_cb (GtkAdjustment *adjust, E2_OutputTabRuntime *rt);
static gboolean _e2_output_button_press_cb (GtkWidget *textview,
	GdkEventButton *event, E2_OutputTabRuntime *rt);
static gboolean _e2_output_popup_menu_cb (GtkWidget *widget, E2_OutputTabRuntime *rt);

//static gboolean output_activated = FALSE;
#ifdef USE_GLIB2_32
static GRecMutex print_mutex;
#else
static GStaticRecMutex print_mutex;
#endif
extern pthread_mutex_t task_mutex;

#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
#define TARGET_NOTEBOOK_TAB 3
static GtkTargetEntry target_table2[] =
{
	{ "GTK_NOTEBOOK_TAB", GTK_TARGET_SAME_APP, TARGET_NOTEBOOK_TAB },
};
static guint n_targets2 = sizeof(target_table2) / sizeof(GtkTargetEntry);
#endif

#ifdef E2_OUTPUTSTYLES
//ansi/xterm colour-codes
//when a corresponding tag is created, it's named "Fcolor0" ... "Fcolor255" or "Bcolor0" ... "Bcolor255"
static gchar *text_colors[256] =
{
	"#000000",	//0 ansi + xterm(sort of) normal
	"#cd0000",	//1
	"#00cd00",	//2
	"#cdcd00",	//3
	"#0000ee",	//4
	"#cd00cd",	//5
	"#00cdcd",	//6
	"#e5e5e5",	//7
	"#7f7f7f",	//8 ansi + xterm(sort of) bright
	"#ff0000",	//9
	"#00ff00",	//10
	"#ffff00",	//11
	"#5c5cff",	//12
	"#ff00ff",	//13
	"#00ffff",	//14
	"#ffffff",	//15

	"#000000",	//16 xterm only
	"#00005f",	//17
	"#000087",	//18
	"#0000af",	//19
	"#0000d7",	//20
	"#0000ff",	//21
	"#005f00",	//22
	"#005f5f",	//23
	"#005f87",	//24
	"#005faf",	//25
	"#005fd7",	//26
	"#005fff",	//27
	"#008700",	//28
	"#00875f",	//29
	"#008787",	//30
	"#0087af",	//31
	"#0087d7",	//32
	"#0087ff",	//33
	"#00af00",	//34
	"#00af5f",	//35
	"#00af87",	//36
	"#00afaf",	//37
	"#00afd7",	//38
	"#00afff",	//39
	"#00d700",	//40
	"#00d75f",	//41
	"#00d787",	//42
	"#00d7af",	//43
	"#00d7d7",	//44
	"#00d7ff",	//45
	"#00ff00",	//46
	"#00ff5f",	//47
	"#00ff87",	//48
	"#00ffaf",	//49
	"#00ffd7",	//50
	"#00ffff",	//51
	"#5f0000",	//52
	"#5f005f",	//53
	"#5f0087",	//54
	"#5f00af",	//55
	"#5f00d7",	//56
	"#5f00ff",	//57
	"#5f5f00",	//58
	"#5f5f5f",	//59
	"#5f5f87",	//60
	"#5f5faf",	//61
	"#5f5fd7",	//62
	"#5f5fff",	//63
	"#5f8700",	//64
	"#5f875f",	//65
	"#5f8787",	//66
	"#5f87af",	//67
	"#5f87d7",	//68
	"#5f87ff",	//69
	"#5faf00",	//70
	"#5faf5f",	//71
	"#5faf87",	//72
	"#5fafaf",	//73
	"#5fafd7",	//74
	"#5fafff",	//75
	"#5fd700",	//76
	"#5fd75f",	//77
	"#5fd787",	//78
	"#5fd7af",	//79
	"#5fd7d7",	//80
	"#5fd7ff",	//81
	"#5fff00",	//82
	"#5fff5f",	//83
	"#5fff87",	//84
	"#5fffaf",	//85
	"#5fffd7",	//86
	"#5fffff",	//87
	"#870000",	//88
	"#87005f",	//89
	"#870087",	//90
	"#8700af",	//91
	"#8700d7",	//92
	"#8700ff",	//93
	"#875f00",	//94
	"#875f5f",	//95
	"#875f87",	//96
	"#875faf",	//97
	"#875fd7",	//98
	"#875fff",	//99
	"#878700",	//100
	"#87875f",	//101
	"#878787",	//102
	"#8787af",	//103
	"#8787d7",	//104
	"#8787ff",	//105
	"#87af00",	//106
	"#87af5f",	//107
	"#87af87",	//108
	"#87afaf",	//109
	"#87afd7",	//110
	"#87afff",	//111
	"#87d700",	//112
	"#87d75f",	//113
	"#87d787",	//114
	"#87d7af",	//115
	"#87d7d7",	//116
	"#87d7ff",	//117
	"#87ff00",	//118
	"#87ff5f",	//119
	"#87ff87",	//120
	"#87ffaf",	//121
	"#87ffd7",	//122
	"#87ffff",	//123
	"#af0000",	//124
	"#af005f",	//125
	"#af0087",	//126
	"#af00af",	//127
	"#af00d7",	//128
	"#af00ff",	//129
	"#af5f00",	//130
	"#af5f5f",	//131
	"#af5f87",	//132
	"#af5faf",	//133
	"#af5fd7",	//134
	"#af5fff",	//135
	"#af8700",	//136
	"#af875f",	//137
	"#af8787",	//138
	"#af87af",	//139
	"#af87d7",	//140
	"#af87ff",	//141
	"#afaf00",	//142
	"#afaf5f",	//143
	"#afaf87",	//144
	"#afafaf",	//145
	"#afafd7",	//146
	"#afafff",	//147
	"#afd700",	//148
	"#afd75f",	//149
	"#afd787",	//150
	"#afd7af",	//151
	"#afd7d7",	//152
	"#afd7ff",	//153
	"#afff00",	//154
	"#afff5f",	//155
	"#afff87",	//156
	"#afffaf",	//157
	"#afffd7",	//158
	"#afffff",	//159
	"#d70000",	//160
	"#d7005f",	//161
	"#d70087",	//162
	"#d700af",	//163
	"#d700d7",	//164
	"#d700ff",	//165
	"#d75f00",	//166
	"#d75f5f",	//167
	"#d75f87",	//168
	"#d75faf",	//169
	"#d75fd7",	//170
	"#d75fff",	//171
	"#d78700",	//172
	"#d7875f",	//173
	"#d78787",	//174
	"#d787af",	//175
	"#d787d7",	//176
	"#d787ff",	//177
	"#d7af00",	//178
	"#d7af5f",	//179
	"#d7af87",	//180
	"#d7afaf",	//181
	"#d7afd7",	//182
	"#d7afff",	//183
	"#d7d700",	//184
	"#d7d75f",	//185
	"#d7d787",	//186
	"#d7d7af",	//187
	"#d7d7d7",	//188
	"#d7d7ff",	//189
	"#d7ff00",	//190
	"#d7ff5f",	//191
	"#d7ff87",	//192
	"#d7ffaf",	//193
	"#d7ffd7",	//194
	"#d7ffff",	//195
	"#ff0000",	//196
	"#ff005f",	//197
	"#ff0087",	//198
	"#ff00af",	//199
	"#ff00d7",	//200
	"#ff00ff",	//201
	"#ff5f00",	//202
	"#ff5f5f",	//203
	"#ff5f87",	//204
	"#ff5faf",	//205
	"#ff5fd7",	//206
	"#ff5fff",	//207
	"#ff8700",	//208
	"#ff875f",	//209
	"#ff8787",	//210
	"#ff87af",	//211
	"#ff87d7",	//212
	"#ff87ff",	//213
	"#ffaf00",	//214
	"#ffaf5f",	//215
	"#ffaf87",	//216
	"#ffafaf",	//217
	"#ffafd7",	//218
	"#ffafff",	//219
	"#ffd700",	//220
	"#ffd75f",	//221
	"#ffd787",	//222
	"#ffd7af",	//223
	"#ffd7d7",	//224
	"#ffd7ff",	//225
	"#ffff00",	//226
	"#ffff5f",	//227
	"#ffff87",	//228
	"#ffffaf",	//229
	"#ffffd7",	//230
	"#ffffff",	//231

	"#080808",	//232
	"#121212",	//233
	"#1c1c1c",	//234
	"#262626",	//235
	"#303030",	//236
	"#3a3a3a",	//237
	"#444444",	//238
	"#4e4e4e",	//239
	"#585858",	//240
	"#626262",	//241
	"#6c6c6c",	//242
	"#767676",	//243
	"#808080",	//244
	"#8a8a8a",	//245
	"#949494",	//246
	"#9e9e9e",	//247
	"#a8a8a8",	//248
	"#b2b2b2",	//249
	"#bcbcbc",	//250
	"#c6c6c6",	//251
	"#d0d0d0",	//252
	"#dadada",	//253
	"#e4e4e4",	//254
	"#eeeeee"	//255
};
#endif

  /*****************/
 /***** utils *****/
/*****************/

#ifdef E2_OUTPUTSTYLES
/**
@brief cleanup allocated memory for @a style and its contents
@param style pointer to data value stored in hash table

@return
*/
static void _e2_output_free_style (E2_OutputStyle *style)
{
	g_free (style->carryover);
	DEALLOCATE (E2_OutputStyle, style);
}
/**
@brief get the styling data for @a origin, after creating that if necessary
@param rt pointer to tab data struct
@param origin name of context

@return the data
*/
static E2_OutputStyle *_e2_output_get_style (E2_OutputTabRuntime *rt, const gchar *origin)
{
	if (rt->styles == NULL)
		rt->styles = g_hash_table_new_full (
			g_str_hash, g_str_equal, g_free,  //origins may be transient
			(GDestroyNotify)_e2_output_free_style);
	E2_OutputStyle *style = g_hash_table_lookup (rt->styles, origin);
	if (style == NULL)
	{
		style = ALLOCATE0 (E2_OutputStyle);
		style->fg = style->bg = -1;
		g_hash_table_insert (rt->styles, g_strdup (origin), style);
	}
	return style;
}
/**
@brief get terminal-style tag for the current buffer, corresponding to @a tagnum
The requested tag is returned from the hash-table tags cache, if present there,
or else the tag is created and added to the cache before returning it.
@param tt enumerator of wanted tag: a terminal code 1..9, or 256 + index of
 a text color, or 512 + index of a background color
@param rt pointer to tab data struct

@return the tag
*/
static GtkTextTag *_e2_output_get_styletag (guint tt, E2_OutputTabRuntime *rt)
{
	gboolean add;
	GtkTextTag *tag;
	gchar tname[12]; //enough for names like "Fcolor255"
#ifdef USE_GTK2_20
	GtkTextTagTable *table = gtk_text_buffer_get_tag_table (rt->buffer);
#endif
	add = TRUE;

	if (rt->style_tags == NULL)
	{
		rt->style_tags = g_hash_table_new_full (g_direct_hash, NULL, NULL, NULL);
		tag = NULL;
	}
	else
		tag = g_hash_table_lookup (rt->style_tags, GINT_TO_POINTER(tt));

	if (tag == NULL)
	{
		//colour?
		if (tt >= 256 && tt < 512)
		{
			snprintf (tname, sizeof(tname), "Fcolor%u", tt-256);
			tag = gtk_text_tag_new (tname);
			g_object_set (G_OBJECT (tag), "foreground", text_colors[tt-256], NULL);
		}
		else if (tt >= 512 && tt < 768)
		{
			 snprintf (tname, sizeof(tname), "Bcolor%u", tt-512);
			 tag = gtk_text_tag_new (tname);
			 g_object_set (G_OBJECT (tag), "background", text_colors[tt-512], NULL);
		}
		else
		{
			switch (tt)
			{
				case 1:
#ifdef USE_GTK2_20
				 tag = gtk_text_tag_table_lookup (table, "bold");
#else
				 tag = gtk_text_tag_table_lookup (rt->buffer->tag_table, "bold");
#endif
				 add = FALSE;
				 break;
				case 2:
				 tag = gtk_text_tag_new ("faint");
				 g_object_set (G_OBJECT (tag), "weight", PANGO_WEIGHT_LIGHT, NULL);
				 break;
				case 3:
#ifdef USE_GTK2_20
				 tag = gtk_text_tag_table_lookup (table, "italic");
#else
				 tag = gtk_text_tag_table_lookup (rt->buffer->tag_table, "italic");
#endif
				 add = FALSE;
				 break;
				case 4:
#ifdef USE_GTK2_20
				 tag = gtk_text_tag_table_lookup (table, "uline");
#else
				 tag = gtk_text_tag_table_lookup (rt->buffer->tag_table, "uline");
#endif
				 add = FALSE;
				 break;
				case 5: //gtk/pango doesn't do blinking, so we fall back to ?
				case 6:
				 tag = gtk_text_tag_new ("blink");
				 g_object_set (G_OBJECT (tag), "variant", PANGO_VARIANT_SMALL_CAPS, "weight", PANGO_WEIGHT_SEMIBOLD, NULL);
				 break;
				case 9:
				 tag = gtk_text_tag_new ("strike");
				 g_object_set (G_OBJECT (tag), "strikethrough", TRUE, NULL);
				 break;
			}
		}
		if (tag != NULL)
		{
			g_hash_table_insert (rt->style_tags, GINT_TO_POINTER(tt), (gpointer)tag);
			if (add)
#ifdef USE_GTK2_20
				gtk_text_tag_table_add (table, tag);
#else
				gtk_text_tag_table_add (rt->buffer->tag_table, tag);
#endif
		}
	}
	return tag;
}
/**
@brief find the end of the terminal control-sequence at @a s
@param s pointer to the escape-character which starts the sequence
@param end pointer to the end of the string

@return pointer to the first byte after the sequence, or NULL if the string ends inside the sequence
*/
static gchar *_e2_output_skip_escape (gchar *s, gchar *end)
{
	gchar *first = s++;
	if (s == end)
		return NULL;
	if (*s == '[')
	{
		//parameters and intermediate bytes, then a final byte
		for (s++; s < end && *s >= 0x20 && *s <= 0x3F; s++);
		if (s < end)
			return (*s >= 0x40 && *s <= 0x7E) ? s + 1 : s;
	}
	else if (strchr ("]PX^_", *s) != NULL)
	{
		//a string (e.g. window title or link), up to BEL or ESC \ character
		for (s++; s < end; s++)
		{
			if (*s == '\a')
				return s + 1;
			if (*s == 27)
			{
				if (s + 1 == end)
					break;
				return (s[1] == '\\') ? s + 2 : s;
			}
			if ((guchar)*s < 0x20)
				return s;
		}
	}
	else
	{
		for (; s < end && *s >= 0x20 && *s <= 0x2F; s++);
		if (s < end)
			return (*s >= 0x30 && *s <= 0x7E) ? s + 1 : s;
	}
	//that long can't be a proper sequence, just ignore the escape
	return (end - first > MAX_SEQUENCE) ? first + 1 : NULL;
}
/**
@brief get the member of the xterm palette which is most like a color
@param rgb array of 3 color components, 0..255

@return index of the color, 16..255
*/
static gint _e2_output_match_color (const gint *rgb)
{
	static const gint levels[6] = { 0, 95, 135, 175, 215, 255 };
	gint i, j, cube, grey, d, cubediff, greydiff;
	//the 6*6*6 color cube
	cube = 16;
	cubediff = 0;
	for (i = 0; i < 3; i++)
	{
		gint best = 0;
		for (j = 1; j < 6; j++)
		{
			if (ABS (levels[j] - rgb[i]) < ABS (levels[best] - rgb[i]))
				best = j;
		}
		cube = cube + best * ((i == 0) ? 36 : (i == 1) ? 6 : 1);
		d = levels[best] - rgb[i];
		cubediff += d * d;
	}
	//24 greys 8, 18 ... 238
	grey = ((rgb[0] + rgb[1] + rgb[2]) / 3 - 3) / 10;
	grey = CLAMP (grey, 0, 23);
	greydiff = 0;
	for (i = 0; i < 3; i++)
	{
		d = 8 + 10 * grey - rgb[i];
		greydiff += d * d;
	}
	return (greydiff < cubediff) ? 232 + grey : cube;
}
/**
@brief update @a style according to a terminal styling sequence ESC[....m
Supported codes:
	0	all attributes off
	1	bold on, or brighter color if one of the first 8 is used
	2	faint on
	3	italic on
	4	underline on
	5,6	blink on N/A for gtk, use semi-bold small caps instead
	7	reverse video on
	8	concealed on
	9	strikethrough on
	21	bold off
	22	normal weight (neither bold nor faint)
	23-29 italic, underline, blink, (N/A), reverse, concealed, strikethrough off
	30-37 text color 0-7
	38	extended text color: 38;5;N or 38;2;R;G;B or same with ':'
	39	default text color
	40-47 background color 0-7
	48	extended background color, like 38
	49	default background color
	90-97 text color 8-15
	100-107 background color 8-15
@param s pointer to the first byte after the ESC[
@param style the data to be updated

@return
*/
static void _e2_output_parse_style (const gchar *s, E2_OutputStyle *style)
{
	gint codes[32];	//values
	gboolean sub[32];	//TRUE for each value which is part of the one before, i.e. after a ':'
	guint count, i, last;

	count = 0;
	codes[0] = 0;
	sub[0] = FALSE;
	for (; *s != 'm'; s++)
	{
		if (*s >= '0' && *s <= '9')
		{
			if (codes[count] < 1000)
				codes[count] = codes[count] * 10 + *s - '0';
		}
		else if (*s == ';' || *s == ':')
		{
			if (++count == G_N_ELEMENTS (codes))
				break;
			codes[count] = 0;
			sub[count] = (*s == ':');
		}
		else
			return; //something private, not a style
	}
	if (count < G_N_ELEMENTS (codes))
		count++;

	for (i = 0; i < count; i = last + 1)
	{
		gint num = codes[i];
		for (last = i; last + 1 < count && sub[last + 1]; last++);

		if (num == 0)
		{
			style->fg = style->bg = -1;
			style->flags = 0;
		}
		else if (num == 4 && last > i && codes[i + 1] == 0) //4:0
			style->flags &= ~STYLE_ULINE;
		else if (num == 6)
			style->flags |= STYLE_BLINK; //no distinct 'blink' rates
		else if (num < 10)
			style->flags |= 1 << num;
		else if (num == 22)
			style->flags &= ~(STYLE_BOLD | STYLE_FAINT);
		else if (num > 20 && num < 30)
			style->flags &= ~(1 << (num - 20));
		else if (num >= 30 && num < 38)
			style->fg = num - 30;
		else if (num == 39)
			style->fg = -1;
		else if (num >= 40 && num < 48)
			style->bg = num - 40;
		else if (num == 49)
			style->bg = -1;
		else if (num >= 90 && num < 98)
			style->fg = num - 90 + 8;
		else if (num >= 100 && num < 108)
			style->bg = num - 100 + 8;
		else if (num == 38 || num == 48)
		{
			gint color = -1;
			gint mode = (i + 1 < count) ? codes[i + 1] : 0;
			guint at = i + 2;
			guint want = (mode == 5) ? 1 : (mode == 2) ? 3 : 0;
			if (last == i) //parts separated by ';'
				last = MIN (i + 1 + want, count - 1);
			else if (mode == 2 && last >= i + 5) //there's a color-space id before the values
				at++;
			if (want > 0 && at + want - 1 <= last)
			{
				if (mode == 5)
				{
					if (codes[at] < 256)
						color = codes[at];
				}
				else if (codes[at] < 256 && codes[at + 1] < 256 && codes[at + 2] < 256)
					color = _e2_output_match_color (codes + at);
			}
			if (color >= 0)
			{
				if (num == 38)
					style->fg = color;
				else
					style->bg = color;
			}
		}
	}
}
/**
@brief apply @a style to part of the text in the buffer associated with @a rt
@param rt pointer to tab data struct
@param style the data to apply
@param start iter for start of the text
@param end iter for end of the text

@return
*/
static void _e2_output_apply_style (E2_OutputTabRuntime *rt, E2_OutputStyle *style,
	GtkTextIter *start, GtkTextIter *end)
{
	guint tagnums[8];
	guint i, count = 0;
	gint fg = style->fg;
	gint bg = style->bg;
	guint flags = style->flags;

	if ((flags & STYLE_BOLD) && ((fg >= 0 && fg < 8) || (bg >= 0 && bg < 8)))
	{
		//bright colors instead of bold
		if (fg >= 0 && fg < 8)
			fg += 8;
		if (bg >= 0 && bg < 8)
			bg += 8;
		flags &= ~STYLE_BOLD;
	}
	if (flags & STYLE_REVERSE)
	{
		gint swap = fg;
		fg = bg;
		bg = swap;
	}
	if (flags & STYLE_HIDDEN)
		fg = bg = 0;	//black on black

	for (i = 1; i < 10; i++)
	{
		if ((flags & (1 << i)) && i != 7 && i != 8)
			tagnums[count++] = i;
	}
	if (fg >= 0)
		tagnums[count++] = 256 + fg;
	if (bg >= 0)
		tagnums[count++] = 512 + bg;
	for (i = 0; i < count; i++)
	{
		GtkTextTag *tag = _e2_output_get_styletag (tagnums[i], rt);
		if (tag != NULL)
			gtk_text_buffer_apply_tag (rt->buffer, tag, start, end);
	}
}
#endif //def E2_OUTPUTSTYLES
/**
@brief get the mark at the end of a line which is to be replaced by the next text for @a origin
@param rt pointer to tab data struct
@param origin name of context

@return the mark, or NULL if there is none
*/
static GtkTextMark *_e2_output_get_return_mark (E2_OutputTabRuntime *rt, const gchar *origin)
{
	gchar *name = g_strconcat (origin, "-del", NULL);	//no translate
	GtkTextMark *mark = gtk_text_buffer_get_mark (rt->buffer, name);
	g_free (name);
	return mark;
}
/**
@brief process a carriage return
The current line will be replaced by the next text for @a origin, if there is any
@param rt pointer to tab data struct
@param origin name of context
@param iter iter for the current end of the text for @a origin

@return
*/
static void _e2_output_return_line (E2_OutputTabRuntime *rt, const gchar *origin,
	const GtkTextIter *iter)
{
	if (_e2_output_get_return_mark (rt, origin) != NULL)
		return;	//nothing was added since the last one
	gchar *name = g_strconcat (origin, "-del", NULL);	//no translate
	gtk_text_buffer_create_mark (rt->buffer, name, iter, TRUE);
	g_free (name);
	GtkTextIter start = *iter;
	gtk_text_iter_set_line_offset (&start, 0);
	gtk_text_buffer_move_mark_by_name (rt->buffer, origin, &start);
}
/**
@brief put text into buffer associated with @a rt
Insertion starts at the GtkTextmark for @a origin, possibly after some adjustment.
If that mark doesn't exist in the buffer, it's created at the end of the buffer.
Also sets @a rt->mark to start of inserted text, more-or-less.
Cursor position is not used or changed.
@param rt pointer to tab data struct
@param origin non-NULL name of buffer context into which text is to be inserted ("default" when appropriate)
@param text the string to be inserted, need not be 0-terminated
@param len no. of bytes to be inserted, may be 0
@param strtiter pointer to iter for returning position of start of insert
@param enditer pointer to iter for returning position of end of insert
@param newline TRUE if newline to be added before the text, if that wouldn't start a line
@param back_prior no. of characters to remove before the inserted text

@return
*/
static void _e2_output_insert_text (E2_OutputTabRuntime *rt, const gchar *origin,
	const gchar *text, gint len, GtkTextIter *strtiter, GtkTextIter *enditer,
	gboolean newline, gint back_prior)
{
	GtkTextBuffer *buffer = rt->buffer;
	GtkTextIter iter;
	gboolean is_default_origin = strcmp (origin, "default") == 0;
	//try to get insertion-point mark - it exists if there has been output in this origin before
	GtkTextMark *origin_mark = gtk_text_buffer_get_mark (buffer, origin);
	//if not, create it at the end
	gboolean is_new = (origin_mark == NULL);
	if (is_new)
	{
		gtk_text_buffer_get_end_iter (buffer, &iter);
		//insertion-point mark has left-gravity, it will stay at left of text inserted there
		origin_mark = gtk_text_buffer_create_mark (buffer, origin, &iter, TRUE);
	}
	else
	{
		//do we have to overwrite a previous message's characters in front of us?
		//(if a previous message had a carriage return '\r' in it)
		GtkTextMark *mark_del = _e2_output_get_return_mark (rt, origin);
		gtk_text_buffer_get_iter_at_mark (buffer, &iter, origin_mark);
		if (mark_del != NULL)
		{
			GtkTextIter iter_del;
			gtk_text_buffer_get_iter_at_mark (buffer, &iter_del, mark_del);
			if (newline || (len > 0 && *text == '\n'))
				//the line is finished, not replaced
				iter = iter_del;
			else if (len > 0)
				gtk_text_buffer_delete (buffer, &iter, &iter_del);
			if (newline || len > 0)
				//no further use this time
				gtk_text_buffer_delete_mark (buffer, mark_del);
		}
		//the default context always outputs to the end of the textview
		//(ie the output is not "glued together")
		if (is_default_origin && (mark_del == NULL || newline))
			gtk_text_buffer_get_end_iter (buffer, &iter);
	}

	//if necessary, insert a newline character before the message because
	//it has a different context from the last one and the last one hasn't
	//printed one yet, or because the message requested it
	gboolean separate = !gtk_text_iter_starts_line (&iter)
		&& (newline ||
			((is_new || is_default_origin)
			&& rt->origin_lastime != NULL && strcmp (rt->origin_lastime, origin)));
	if (separate)
		gtk_text_buffer_insert (buffer, &iter, "\n", 1);
	else if (back_prior > 0)
	{	//want to backspace into previous stored text for this context, in the same line
		GtkTextIter backi = iter;
		gint offset = gtk_text_iter_get_line_offset (&iter);
		gtk_text_iter_set_line_offset (&backi, MAX (0, offset - back_prior));
		gtk_text_buffer_delete (buffer, &backi, &iter);
	}

	//move the scroll-helper mark
	gtk_text_buffer_move_mark (buffer, rt->mark, &iter);
	*strtiter = iter;
	//finally, put content (if any) in
	if (len > 0)
	{
		gint offset = gtk_text_iter_get_offset (&iter);
		gtk_text_buffer_insert (buffer, &iter, text, len);
		gtk_text_buffer_get_iter_at_offset (buffer, strtiter, offset);
		//text between others with the same style would get that too
		GSList *tags = gtk_text_iter_get_tags (strtiter);
		if (tags != NULL)
		{
			g_slist_free (tags);
			gtk_text_buffer_remove_all_tags (buffer, strtiter, &iter);
		}
#ifdef E2_OUTPUTSTYLES
		E2_OutputStyle *style = (rt->styles == NULL) ? NULL :
			g_hash_table_lookup (rt->styles, origin);
		if (style != NULL)
			_e2_output_apply_style (rt, style, strtiter, &iter);
#endif
	}
	*enditer = iter;
	//re-position ready for next insertion
	gtk_text_buffer_move_mark (buffer, origin_mark, &iter);

	//protect threaded clearing of origin_buffer
#ifdef USE_GLIB2_32
	g_rec_mutex_lock (&print_mutex);
#else
	g_static_rec_mutex_lock (&print_mutex);
#endif
	if (rt->origin_lastime == NULL || strcmp (rt->origin_lastime, origin))
	{
		//save the origin of the last message
		g_free (rt->origin_lastime);
		rt->origin_lastime = g_strdup (origin);
	}
#ifdef USE_GLIB2_32
	g_rec_mutex_unlock (&print_mutex);
#else
	g_static_rec_mutex_unlock (&print_mutex);
#endif
}
/**
@brief set flag according to whether @a iter in an output pane text buffer is presently visible

@param rt output pane tab runtime data struct
@param iter pointer to data for the position in @a text_view that is to be checked

@return
*/
static void _e2_output_iter_check_visible (E2_OutputTabRuntime *rt,
	VOLATILE GtkTextIter *iter)
{
	GdkRectangle visible_rect, iter_rect;
	gtk_text_view_get_visible_rect (rt->text, &visible_rect);
	gtk_text_view_get_iter_location (rt->text, iter, &iter_rect);
	gboolean off =
	//this makes the pane scroll 1 line too many, but is faster
	 ((iter_rect.y + iter_rect.height) > (visible_rect.y + visible_rect.height)
	//this causes jiggling, due to trailing blank line (\n at line-ends) being
	//re-scrolled off-screeen-bottom
//	 (iter_rect.y > (visible_rect.y + visible_rect.height)
	|| iter_rect.y < visible_rect.y);
	//atomic change to minimise race with continuing output
	g_atomic_int_set (&rt->onscreen, (off) ? 0:1);
}
/**
@brief move the 'page' displayed in the output pane, relative to its text content

@param down TRUE to move down, FALSE to move up
@param arg string containing a number, the no. of 'moves'
@param page TRUE move @a arg 'pages', FALSE move @a arg 'steps'

@return
*/
static void _e2_output_scroll_helper (gboolean down, gchar *arg, gboolean page)
{
	printd (DEBUG, "scroll_helper (down:%d,arg:%s,page:%d)", down, arg, page);
	E2_OutputTabRuntime *rt = &app.tab;
	g_return_if_fail (rt->scroll != NULL);
	gchar *end = NULL;
	gdouble times = 1.0;
	if (arg != NULL)
		times = g_ascii_strtod (arg, &end);
	if (end == arg)
		times = 1.0;
	GtkAdjustment *vadj;
	vadj = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (rt->scroll));
	gdouble value = gtk_adjustment_get_value (vadj);
	gdouble inc = page ?
#ifdef USE_GTK2_14
		gtk_adjustment_get_page_increment (vadj):
		gtk_adjustment_get_step_increment (vadj);
#else
		vadj->page_increment : vadj->step_increment;
#endif

	if (down)
	{
		value += (inc * times);
		gdouble rest =
#ifdef USE_GTK2_14
			gtk_adjustment_get_upper (vadj) - gtk_adjustment_get_page_size (vadj);
#else
			vadj->upper - vadj->page_size;
#endif
		if (value > rest)
			value = rest;
	}
	else
		value -= (inc * times);

	gtk_adjustment_set_value (vadj, value);
}
/**
@brief set a mark at the position of the bottom-left of the output pane
This supports e2_output_scroll_to_bottom()
@param rt pointer to tab data

@return
*/
void e2_output_mark_end (E2_OutputTabRuntime *rt)
{
	g_return_if_fail (rt->scroll != NULL);

	GdkRectangle visible_rect;
	gtk_text_view_get_visible_rect (rt->text, &visible_rect);

	GtkTextIter iter;
	gtk_text_view_get_iter_at_location (rt->text, &iter,
		visible_rect.x, visible_rect.y + visible_rect.height - 1);

	GtkTextMark *mark = gtk_text_buffer_get_mark (rt->buffer, "bottom-scroll");
	if (mark != NULL)
		gtk_text_buffer_move_mark (rt->buffer, mark, &iter);
	else
		gtk_text_buffer_create_mark (rt->buffer, "bottom-scroll", &iter, TRUE);
}
/**
@brief idle callback to scroll the 'page' displayed in an output-pane tab to the end of content
Expects BGL open/off
@param rt pointer to data for the relevant output tab

@return FALSE to remove the source
*/
static gboolean _e2_output_do_scroll (E2_OutputTabRuntime *rt)
{
	if (rt->scroll != NULL)
	{
		GtkTextMark *mark = gtk_text_buffer_get_mark (rt->buffer, "bottom-scroll");
		if (G_LIKELY (mark != NULL))
		{
			CLOSEBGL
			gtk_text_view_scroll_to_mark (rt->text, mark, 0.0, TRUE, 0.0, 1.0);
			OPENBGL
		}
	}
	return FALSE;
}
/**
@brief move the 'page' displayed in the output pane, to show a point at the bottom

@param rt pointer to tab data

@return
*/
void e2_output_scroll_to_end (E2_OutputTabRuntime *rt)
{
	//this won't work if a higher priority is applied
	g_idle_add ((GSourceFunc) _e2_output_do_scroll, rt);
}
/**
@brief move the displayed text window to show text printed by a child process

@param item UNUSED the selected item from a children-menu
@param rt pointer to data for the command related to @a item, or NULL for "no children" item

@return
*/
static void _e2_output_scroll_to_child (GtkMenuItem *item, E2_TaskRuntime *rt)
{
	if (rt != NULL)
	{	//we have a child
		pthread_mutex_lock (&task_mutex);
		GList *member = g_list_find (app.taskhistory, rt);
		pthread_mutex_unlock (&task_mutex);
		if (member != NULL)	//command data still exists
		{
			//the buffer may be cleared while the menu is active,
			//so check again for matching content
			GtkTextMark *origin_mark = gtk_text_buffer_get_mark
				(app.tab.buffer, rt->pidstr);
			if (origin_mark != NULL)
				gtk_text_view_scroll_to_mark (app.tab.text, origin_mark, 0.0,
					TRUE, 0.0, 1.0);
			else
			{
				gchar *msg = g_strdup_printf (_("Cannot find any output from process %s"), rt->pidstr);
				e2_output_print_error (msg, TRUE);
			}
		}
	}
}
#ifndef USE_GTK3_22
/**
@brief set popup menu position

This function is supplied when calling gtk_menu_popup(), to position
the displayed menu.
set @a push_in to TRUE for menu completely inside the screen,
FALSE for menu clamped to screen size

@param menu the GtkMenu to be positioned
@param x place to store gint representing the menu left
@param y place to store gint representing the menu top
@param push_in place to store pushin flag
@param textview output pane widget in focus when the menu key was pressed

@return
*/
void e2_output_set_menu_position (GtkWidget *menu, gint *x, gint *y,
	gboolean *push_in, GtkWidget *textview)
{
	gint left, top;
	GtkAllocation alloc;
	gtk_window_get_position (GTK_WINDOW (app.main_window), &left, &top);
#ifdef USE_GTK3_0
	//gtk3 reports different value for textview alloc.y ?!
	gtk_widget_get_allocation (app.main_window, &alloc);
	top = top + alloc.height * app.window.output_paned_ratio;
#endif
#ifdef USE_GTK2_18
	gtk_widget_get_allocation (textview, &alloc);
#else
	alloc = textview->allocation;
#endif
	*x = left + alloc.x + alloc.width/2 - 30;
#ifdef USE_GTK3_0
	if (alloc.height < 100)
		*y = top + alloc.y;
	else
		*y = top + alloc.y + alloc.height/2 - 50;
#else
	if (alloc.height < 100)
		*y = top + alloc.y;
	else
		*y = top + alloc.y + alloc.height/2 - 50;
#endif
	*push_in = FALSE;
}
#endif //ndef USE_GTK3_22
/**
@brief update output pane text wrapping and horizontal scrolling

This is a hook fn

@param pvalue pointerised configured mode (none, everywhere, or words)
@param rt pointer to data struct for an output pane tab

@return TRUE always, so func is not delisted after run
*/
static gboolean _e2_output_set_op_wrap_hook (gpointer pvalue, E2_OutputTabRuntime *rt)
{
	gint value = GPOINTER_TO_INT (pvalue);
	//Keep saved option values; words wider than the pane must wrap too.
	GtkWrapMode mode = (value == GTK_WRAP_WORD) ? GTK_WRAP_WORD_CHAR : value;
	gtk_text_view_set_wrap_mode (rt->text, mode);
#ifdef USE_GTK3_16
	//Do not let GTK3 size the pane from the previous unwrapped layout.
	GtkPolicyType wrapped_policy = GTK_POLICY_EXTERNAL;
#else
	GtkPolicyType wrapped_policy = GTK_POLICY_NEVER;
#endif
	gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (rt->scroll),
		(mode == GTK_WRAP_NONE) ? GTK_POLICY_AUTOMATIC : wrapped_policy,
		GTK_POLICY_AUTOMATIC);
	if (mode != GTK_WRAP_NONE)
		gtk_adjustment_set_value (gtk_scrolled_window_get_hadjustment
			(GTK_SCROLLED_WINDOW (rt->scroll)), 0);
	return TRUE;
}
/**
@brief execute action corresponding to item selected from filetype tasks menu
This is the callback for handling a selection of a filetype action from
the context menu
@param widget the activated menu item widget

@return
*/
static void _e2_output_choose_filetype_action_cb (GtkMenuItem *menu_item)
{
	gpointer *command = g_object_get_data (G_OBJECT (menu_item), "e2-file-operation");
	NEEDCLOSEBGL
	e2_command_run ((gchar *) command, E2_COMMAND_RANGE_DEFAULT, menu_item
#ifdef E2_COMMANDQ
	, FALSE
#endif
	);
	NEEDOPENBGL
}
/**
@brief populate @a menu with items for the actions for a filetype
Each member of @a actions is like "command" or "label@command"
@param text the path of the item to open, utf8 string
@param menu the menu widget to which the action menu-items are to be added
@param actions NULL-terminated array of utf8 strings, each a command for a filetype

@return
*/
static void _e2_output_menu_create_filetype_actions_menu (gchar *text,
	GtkWidget *menu, const gchar **actions)
{
	gchar *sep, *fullcmd;
	GtkWidget *menu_item;

	while (*actions != NULL)
	{
		const gchar *icon = e2_filetype_get_action_icon (*actions);
		if ((sep = strchr (*actions, '@')) != NULL)  //if always ascii @, don't need g_utf8_strchr()
		{
			*sep = '\0';
			menu_item = e2_menu_add (menu, (gchar *)*actions, icon, NULL,
				_e2_output_choose_filetype_action_cb, NULL);
			fullcmd = e2_utils_get_item_command (sep + sizeof (gchar), text);
			*sep = '@';	//revert to original form (this is the 'source' data)
		}
		else
		{
			menu_item = e2_menu_add (menu, (gchar *)*actions, icon, NULL,
				_e2_output_choose_filetype_action_cb, NULL);
			fullcmd = e2_utils_get_item_command (*actions, text);
		}
		g_object_set_data_full (G_OBJECT (menu_item), "e2-file-operation", fullcmd,
			g_free);
		actions++;
	}
}
/**
@brief create a filetypes sub-menu for @a menu

@param menu menu widget to populate
@param item UTF-8 string describing the item to process, may have absolute or relative or no path

@return
*/
static void _e2_output_populate_filetype_menu (GtkWidget *menu, gchar *item)
{
	struct stat statbuf;
	E2_ERR_DECLARE

	gchar *usepath = e2_utils_translate_relative_path (curr_view->dir, item);
	gsize len = strlen (usepath);
	if (len > 1)
		*(usepath + len - sizeof(gchar)) = '\0'; //stat() hates trailing separator
	gchar *local = F_FILENAME_TO_LOCALE (usepath);
#ifdef E2_VFS
# ifdef E2_VFSTMP
	get relevant spacedata, or allow only local (NULL)
# endif
	VPATH sdata = {local, NULL};
	if (e2_fs_stat (&sdata, &statbuf E2_ERR_PTR()))
#else
	if (e2_fs_stat (local, &statbuf E2_ERR_PTR()))
#endif
	{
#ifdef E2_VFSTMP
		//FIXME handle error
#endif
		E2_ERR_CLEAR
		g_free (usepath);
		F_FREE (local, usepath);
		return;
	}

	gboolean exec;
	const gchar **actions = NULL;
	gchar *ext, *ext2 = NULL, *mimetype = NULL;
	gchar *base = g_path_get_basename (item);
#ifdef E2_VFS
	if (e2_fs_is_dir3 (&sdata E2_ERR_NONE()))
#else
	if (e2_fs_is_dir3 (local E2_ERR_NONE()))
#endif
	{
		exec = FALSE;	//no special treatment of dirs
		ext = ext2 = g_strconcat (".", _("<directory>"), NULL);
	}
	else
	{
		exec = e2_fs_is_exec2 (
#ifdef E2_VFS
			&sdata E2_ERR_NONE());
#else
			local E2_ERR_NONE());
#endif
		if (!exec)
#ifdef E2_VFS
			mimetype = e2_utils_get_mimetype (&ddata);
#else
			mimetype = e2_utils_get_mimetype (local);
#endif
		//extension is the part of the name after the leftmost '.'
		ext = (*base == '.') ? base + sizeof (gchar) : base; //FIXME generalise hidden-item test
		ext = strchr (ext, '.');	//'.' is ascii
		if ((ext == NULL || *(ext + sizeof (gchar)) == '\0')  //no extension
			&& e2_fs_is_text (
#ifdef E2_VFS
				&sdata E2_ERR_NONE()))
#else
				local E2_ERR_NONE()))
#endif
			//fake text extension
			//too bad if this is not a recognised text extension in filetypes data
			ext = ".txt";
	}
	if (ext != NULL)
	{
		//check all possible extensions for a matching filetype
		do
		{
			//skip leading dot "."
			ext += sizeof (gchar);	//ascii '.'. always single char
			actions = e2_filetype_get_actions (ext);
			if (actions != NULL)
			{
				_e2_output_menu_create_filetype_actions_menu (usepath, menu, actions);
				break;
			}
		} while ((ext = strchr (ext, '.')) != NULL);	//always ascii '.', don't need g_utf8_strchr()
	}
	if (exec)
	{
		//add exec-filetype items unless item has been found in that type already
		const gchar **acts2 = e2_filetype_get_actions (_("<executable>"));
		if (acts2 != NULL && acts2 != actions)
			_e2_output_menu_create_filetype_actions_menu (usepath, menu, acts2);
		//add any relevant desktop-file actions
		gchar *localname = F_FILENAME_TO_LOCALE (base);
		e2_menu_add_desktop_actions (menu, localname);
		F_FREE (localname, base);
	}
	else if (mimetype != NULL)
	{
		e2_menu_add_desktop_mime (menu, mimetype);
		g_free (mimetype);
	}
	g_free (usepath);
	F_FREE (local, usepath);
	g_free (base);
	if (ext2 != NULL)
		g_free (ext2);
}
/**
@brief check for or open a taskable item, asking for choice if @a run is TRUE
Expects BGL on/closed
@param item UTF-8 string describing the item to open, may have absolute or relative or no path
@param run TRUE to execute a matched command, FALSE to just return the match status

@return TRUE if the item was processed (@a run = FALSE) or found (@a run = TRUE)
*/
static gboolean _e2_output_open_text (gchar *item, gboolean run)
{
	gboolean retval;
	struct stat statbuf;
	gchar *usepath, *local;

	usepath = e2_utils_translate_relative_path (curr_view->dir, item);
	gsize len = strlen (usepath);
	if (len > 1)
		*(usepath + len - sizeof(gchar)) = '\0'; //stat() hates trailing separator
	local = F_FILENAME_TO_LOCALE (usepath);

	//make sure the text means something
#ifdef E2_VFS
# ifdef E2_VFSTMP
	assume text from local command run on local items
# endif
	VPATH sdata = { local, NULL };

	if (e2_fs_stat (&sdata, &statbuf E2_ERR_NONE()))
#else
	if (e2_fs_stat (local, &statbuf E2_ERR_NONE()))
#endif
	{
		retval = FALSE;
		if (run)
		{
			gchar *msg = g_strdup_printf (_("Cannot get information about %s"), item);
			e2_output_print_error (msg, TRUE);
		}
	}
	else if (run)
	{
#ifdef E2_VFS
		retval = e2_task_backend_open (&sdata, TRUE);
#else
		retval = e2_task_backend_open (local, TRUE);
#endif
	}
	else
	{	//just check for a known filetype
#ifdef E2_VFS
		if (e2_fs_is_dir3 (&sdata E2_ERR_NONE())	//we can always handle dirs
		|| !e2_fs_access (&sdata, X_OK E2_ERR_NONE()))	//and executable items
#else
		if (e2_fs_is_dir3 (local E2_ERR_NONE())	//we can always handle dirs
		|| !e2_fs_access (local, X_OK E2_ERR_NONE()))	//and executable items
#endif
			retval = TRUE;
		else
		{
			gchar *base = g_path_get_basename (item);
			gchar *ext = strchr (base, '.');	//assumes '.' is ascii
			if (ext == NULL //no extension
				|| ext == base) //hidden file
			{
#ifdef E2_VFS
				retval = e2_fs_is_text (&sdata E2_ERR_NONE());
#else
				retval = e2_fs_is_text (local E2_ERR_NONE());
#endif
			}
			else
			{
				gchar *action;
				retval = FALSE;
				do
				{
					ext += sizeof (gchar); //skip the . prefix
					action = e2_filetype_get_default_action (ext);
					if (action != NULL)
					{
						retval = TRUE;
						g_free (action);
						break;
					}
				} while ((ext = strchr (ext, '.')) != NULL);	//if always ascii '.', don't need g_utf8_strchr()
			}
			g_free (base);
		}
	}
	g_free (usepath);
	F_FREE (local, usepath);
	return retval;
}

static gunichar *_e2_output_unistrchr (gunichar *stack, guint len, gunichar needle)
{
	guint i;
	for (i = 0; i < len; i++)
	{
		if (stack[i] == needle)
			return &stack[i];
	}
	return NULL;
}

/**
@brief get and optionally select text (if any) surrounding event-position
If there is a selection at cursor position, that selection is returned.
Otherwise surrounding whitespace or newline chars are scanned for.
@param x event x coordinate
@param y event y coordinate
@param rt pointer to data struct for output pane tab
@param select TRUE to select text if any

@return newly allocated string containing item, or NULL if no suitable text found
*/
static gchar *_e2_output_get_item_at_pointer (gint x, gint y,
	E2_OutputTabRuntime *rt, gboolean select)
{
	GtkTextIter iter, start, end;
	gint buffer_x, buffer_y;
	gboolean quoted;
	gunichar c, d;
	gtk_text_buffer_get_bounds (rt->buffer, &start, &end);
	if (gtk_text_iter_equal (&start, &end))
		return NULL;
	gtk_text_view_window_to_buffer_coords (rt->text, GTK_TEXT_WINDOW_TEXT,
		x, y, &buffer_x, &buffer_y);
	gtk_text_view_get_iter_at_location (rt->text, &iter, buffer_x, buffer_y);
	if (!gtk_text_buffer_get_selection_bounds (rt->buffer, &start, &end)
		|| !gtk_text_iter_in_range (&iter, &start, &end))
	{
		c = gtk_text_iter_get_char (&iter);
		if (g_unichar_isspace (c))
			return NULL;
		const gchar *breakers = e2_option_str_get ("output-select-separators");
//		if (*breakers == \'0') if space-checks are folded into this
//			breakers = " ";
		glong sepcount = 0;
		gunichar *bounds = g_utf8_to_ucs4_fast (breakers, -1, &sepcount);
		//word separators include valid path chars, so need char iteration
		while (gtk_text_iter_backward_char (&iter))
		{
			c = gtk_text_iter_get_char (&iter);
			if (g_unichar_isspace (c))
			{
				gtk_text_iter_forward_char (&iter);
				break;
			}
			else if (sepcount > 0 && _e2_output_unistrchr (bounds, sepcount, c) != NULL)
			{
				gtk_text_iter_forward_char (&iter);
				break;
			}
		}
		c = gtk_text_iter_get_char (&iter);
		quoted = (c == (gunichar) '"' || c == (gunichar) '\'');
		if (quoted)
			gtk_text_iter_forward_char (&iter);
		start = iter;
		while (!gtk_text_iter_is_end (&iter))
		{
			d = gtk_text_iter_get_char (&iter);
			if ((quoted && d == c)
				|| g_unichar_isspace (d)
				|| (sepcount > 0 && _e2_output_unistrchr (bounds, sepcount, d) != NULL))
				break;
			gtk_text_iter_forward_char (&iter);
		}
		g_free (bounds);
		end = iter;
		if (gtk_text_iter_equal (&start, &end))
			return NULL;

		if (select)
			gtk_text_buffer_select_range (rt->buffer, &start, &end);
	}

	return (gtk_text_iter_get_text (&start, &end));
}
/**
@brief construct and pop up destroyable context-menu for output-pane

@param textview the textview widget where the click/press happened
@param event_button which mouse button was clicked (0 for a menu-key press)
@param event_time time that the event happened (0 for a menu-key press)
@param rt runtime struct for the tab being processed
@param anchor optional tab-strip button to attach the menu to

@return
*/
static void _e2_output_show_context_menu (GtkWidget *textview,
	guint event_button, gint event_time, E2_OutputTabRuntime *rt, GtkWidget *anchor)
{
	if (!GTK_IS_TEXT_VIEW (textview) || rt == NULL || !GTK_IS_TEXT_BUFFER (rt->buffer))
		return;
#ifdef E2_VTE
	/* A right-click is handled before GtkTextView's default focus handler.
	 * Select the clicked log for actions which use app.tab or the active pane,
	 * then use its current runtime for callbacks which take an explicit tab. */
	e2_output_select_notebook (rt->book);
	gtk_widget_grab_focus (textview);
	rt = &app.tab;
#endif
	gchar *item_name;
	GtkWidget *item;
	GtkWidget *menu = e2_menu_get ();
	//Items use the tab and its textview. A closed menu exists for some more time,
	//and follows changes of options then, so it mustn't outlive the tab
	g_signal_connect_object (G_OBJECT (textview), "destroy",
		G_CALLBACK (gtk_widget_destroy), menu, G_CONNECT_SWAPPED);
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
	if (!rt->detached)
	{
#endif
#ifdef E2_VTE
        e2_menu_add_action (menu, _("_Find"), STOCK_NAME_FIND,
            _("Find text in the command log"), "terminal.find", NULL);
        e2_menu_add_action (menu, _("_Hide tools"), "output_hide"E2ICONTB,
            _("Return to the file list"), "terminal.hide_tools", NULL);
        e2_menu_add_action (menu, _("_Expand / restore view"), STOCK_NAME_ZOOM_FIT,
            _("Expand this view, or restore the file lists and both tools areas"), "terminal.expand_tools", NULL);
#else
		item_name = g_strconcat (_A(10),".",_A(33),NULL);
		e2_menu_add_action (menu, _("_Hide"), "output_hide"E2ICONTB,
			_("Do not show the output pane"), item_name, "1");  //no arg-string translation
		g_free (item_name);
		item_name = g_strconcat (_A(10),".",_A(33),NULL);
		e2_menu_add_action (menu, _("_Toggle full"),
			(app.window.output_paned_ratio > 0.01) ?
				STOCK_NAME_ZOOM_FIT : STOCK_NAME_ZOOM_OUT,
			_("Toggle output pane size to/from the full window size"),
			item_name, "0,*");  //no string translation
		g_free (item_name);

#endif

#ifndef E2_VTE
		item_name = g_strconcat (_A(10),".",_A(31),NULL);
		e2_menu_add_action (menu, _("_New tab"), STOCK_NAME_ADD,
			_("Add another tab for the output pane"), item_name, NULL);
		g_free (item_name);
		item_name = g_strconcat (_A(10),".",_A(45),NULL);
		item = e2_menu_add_action (menu, _("_Remove tab"), STOCK_NAME_REMOVE,
			_("Close this this tab"), item_name, NULL);
		g_free (item_name);
		if (item != NULL && gtk_notebook_get_n_pages (GTK_NOTEBOOK (rt->book)) == 1)
			gtk_widget_set_sensitive (item, FALSE);
#endif
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
	}
	else //rt->detached
	{
		e2_menu_add (menu, _("_Attach"), NULL,
		_("Move this tab back to output pane"), _e2_output_tabattach_cb, rt);
	}
#endif

	e2_menu_add_separator (menu);

#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
	e2_menu_add (menu, _("C_lear"), STOCK_NAME_CLEAR,
		_("Clear this tab"), _e2_output_clear_cb, rt);
#else
	item_name = g_strconcat (_A(10),".",_A(36),NULL);
	e2_menu_add_action (menu, _("C_lear"), STOCK_NAME_CLEAR,
		_("Clear this tab"), item_name, NULL);
	g_free (item_name);
#endif
	item = e2_menu_add (menu, _("_Copy"), STOCK_NAME_COPY,
		_("Copy selected text"), _e2_output_copy_cb, rt);
	gtk_widget_set_sensitive (item,
		gtk_text_buffer_get_selection_bounds (rt->buffer, NULL, NULL));
/*	e2_menu_add (menu, _("Save as.."), "save_selection"E2ICOND,	//no suitable mnemonic
		_("Save the selected text"), _e2_output_savesel_cb, rt);
	if (!gtk_text_buffer_get_selection_bounds (rt->buffer, NULL, NULL))
		gtk_widget_set_sensitive (item, FALSE); */
	e2_menu_add (menu, _("_Edit"), STOCK_NAME_EDIT,
		_("Edit the tab contents"), _e2_output_edit_cb, rt);

	item = e2_menu_add (menu, _("_Open"), STOCK_NAME_EXECUTE, NULL, NULL, NULL);

	gint x, y;
#ifdef USE_GTK3_0
/* we arrived here via
  _e2_output_button_press_cb(), GDK_BUTTON_PRESS event, event_button = 3, useful event->device
OR
  _e2_output_popup_menu_cb(), GDK_KEY_PRESS event event_button = 0, device is keyboard
*/
	if (e2_utils_get_pointer_position (textview, &x, &y))
#else //gtk 2
	if (gdk_window_get_pointer (
# ifdef USE_GTK2_14
			gtk_widget_get_window (textview),
# else
			textview->window,
# endif
			&x, &y, NULL) != NULL)
#endif
		item_name = _e2_output_get_item_at_pointer (x, y, rt, FALSE);
	else
		item_name = NULL;

	if (item_name == NULL || !_e2_output_open_text (item_name, FALSE))
		gtk_widget_set_sensitive (item, FALSE);
	else
	{
		GtkWidget *submenu = e2_menu_get ();
		_e2_output_populate_filetype_menu (submenu, item_name);
		gtk_menu_item_set_submenu (GTK_MENU_ITEM (item), submenu);
		gtk_widget_show (submenu);
	}
	g_free (item_name);	//??

/*	item_name = g_strconcat (_A(10),".",_A(57),NULL);
	e2_menu_add_action (menu, _("C_ommand help"), STOCK_NAME_HELP,
		_("Show information about using the command line"),
		item_name, NULL);
	g_free (item_name);
*/
	item = e2_menu_add (menu, _("Co_mmand output"), "ps"E2ICONTB,
		_("Show output from a completed command"), NULL, NULL);
	GtkWidget *submenu = e2_menu_create_child_menu (E2_CHILD_OUTPUT,
		_e2_output_scroll_to_child);
	if (submenu == NULL)
		gtk_widget_set_sensitive (item, FALSE);
	else
		gtk_menu_item_set_submenu (GTK_MENU_ITEM (item), submenu);

#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
	if (!rt->detached)
	{
#endif
		e2_menu_add_separator (menu);
		submenu = e2_menu_add_submenu (menu, _("_Settings"), STOCK_NAME_PREFERENCES);
		e2_menu_create_options_menu (GTK_WIDGET (rt->text), submenu,
			rt->opt_wrap, NULL, NULL,
#ifndef E2_VTE
            app.output.opt_show_on_new, NULL, NULL,
#endif
			app.output.opt_show_on_focus_in, NULL, NULL,
			app.output.opt_hide_on_focus_out, NULL, NULL,
			app.output.opt_jump, NULL, NULL,
			app.output.opt_jump_follow, NULL, NULL,
			app.output.opt_jump_end, NULL, NULL,
			NULL);
		item_name = g_strconcat (_A(3),".",_A(34),NULL);
		e2_menu_add_action (submenu, _("_Other"), NULL,
			_("Open the configuration dialog at the output options page"),
			item_name, _C(28)); //_("output")
		g_free (item_name);
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
	}
#endif
	g_signal_connect (G_OBJECT (menu), "selection-done",
		G_CALLBACK (e2_menu_selection_done_cb), NULL);
    if (anchor != NULL)
    {
        e2_menu_popup_below (menu, anchor);
        return;
    }
#ifdef USE_GTK3_22
	if (event_button == 0)
	{
		GtkWidget *parent = gtk_widget_get_parent (textview);
		e2_menu_popup_at_widget (menu, parent);
	}
	else
		gtk_menu_popup_at_pointer (GTK_MENU (menu), NULL);	
#else
	if (event_button == 0)
		gtk_menu_popup ((GtkMenu*)menu, NULL, NULL,
			(GtkMenuPositionFunc) e2_output_set_menu_position, textview, 0, event_time);
	else
		//this was a button-3 click
		gtk_menu_popup ((GtkMenu*)menu, NULL, NULL,
			NULL, NULL, event_button, event_time);
#endif
}
/**
@brief create a new textview and buffer and some basic tags

@param rt runtime data struct for the tab (NOT app.tab)

@return scrolled window containing a textview
*/
static GtkWidget *_e2_output_create_view (E2_OutputTabRuntime *rt)
{
	//init some vars
	//at the outset, assume that the current content is on-screen
	rt->onscreen = 1;
	//visible flag is set elsewhere, depending on cache data
	//create scrolled window
	rt->scroll = e2_widget_get_sw (GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC,
		GTK_SHADOW_OUT);
	g_object_set_data (G_OBJECT (rt->scroll), "e2-output-tab", rt);

	//create text view
	rt->text = GTK_TEXT_VIEW (gtk_text_view_new ());
	gtk_container_add (GTK_CONTAINER (rt->scroll), GTK_WIDGET (rt->text));
	gtk_text_view_set_editable (rt->text, FALSE);
	gtk_text_view_set_cursor_visible (rt->text, FALSE);
//	allow focus so popup menu signal can happen, & can select text in the pane
//	GTK_WIDGET_UNSET_FLAGS (rt->text, GTK_CAN_FOCUS);

	_e2_output_set_op_wrap_hook
		(GINT_TO_POINTER (e2_option_int_get ("output-wrap-mode")), rt);
	gtk_text_view_set_left_margin (rt->text,
		e2_option_int_get ("output-left-margin"));
	gtk_text_view_set_right_margin (rt->text,
		e2_option_int_get ("output-right-margin"));
	e2_widget_set_font (GTK_WIDGET (rt->text), e2_utils_get_output_font ());
	//signal used for "links" in the output pane
//	g_signal_connect (G_OBJECT (rt->text), "motion-notify-event",
//		G_CALLBACK (test_cb), NULL);
	gtk_widget_set_events (GTK_WIDGET (rt->text),
		gtk_widget_get_events (GTK_WIDGET (rt->text))
		| GDK_POINTER_MOTION_MASK | GDK_POINTER_MOTION_HINT_MASK);
	g_signal_connect (G_OBJECT (rt->text), "popup-menu",
		G_CALLBACK (_e2_output_popup_menu_cb), rt);

#ifdef E2_MOUSECUSTOM
	e2_output_register_pointerbindings (GTK_WIDGET (rt->text));
#endif
	//this cb does generic stuff whether or not E2_MOUSECUSTOM applies
	g_signal_connect (G_OBJECT (rt->text), "button-press-event",
		G_CALLBACK (_e2_output_button_press_cb), rt);
//	g_signal_connect_after (G_OBJECT (rt->text), "button-release-event",
//		G_CALLBACK (_e2_output_button_release_cb), rt); if this is used, log the presses
	e2_output_register_keybindings (GTK_WIDGET (rt->text));

	//arrange to retain any manual scroll away from latest output
	//YUK no "activate" available, nor so for any ancestor
//	g_signal_connect_after (G_OBJECT (rt->text->vadjustment), "value-changed",
	GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment
		(GTK_SCROLLED_WINDOW (rt->scroll));
	g_signal_connect_after (G_OBJECT (vadj), "value-changed",
		G_CALLBACK (_e2_output_scrolled_cb), rt);

	gtk_widget_show (GTK_WIDGET (rt->text));

	rt->buffer = gtk_text_view_get_buffer (rt->text);

	gtk_text_buffer_create_tag (rt->buffer, "bold", "weight", PANGO_WEIGHT_BOLD, NULL);
	gtk_text_buffer_create_tag (rt->buffer, "italic", "style", PANGO_STYLE_ITALIC, NULL);
	gtk_text_buffer_create_tag (rt->buffer, "uline", "underline", PANGO_UNDERLINE_SINGLE, NULL);
	gtk_text_buffer_create_tag (rt->buffer, "small", "weight", PANGO_WEIGHT_NORMAL,
		"size", (gint) (PANGO_SCALE_SMALL * app.output.font_size), NULL);
	gtk_text_buffer_create_tag (rt->buffer, "cmand", "foreground",
		e2_option_str_get ("color-command"), NULL);
	gtk_text_buffer_create_tag (rt->buffer, "posit", "foreground",
		e2_option_str_get ("color-positive"), NULL);
	gtk_text_buffer_create_tag (rt->buffer, "negat", "foreground",
		e2_option_str_get ("color-negative"), NULL);
	gtk_text_buffer_create_tag (rt->buffer, "unimp", "foreground",
		e2_option_str_get ("color-unimportant"), NULL);
/* these not needed unless output links are parsed
	gtk_text_buffer_create_tag (rt->tab.buffer, "link", "foreground", "blue",
		"underline", PANGO_UNDERLINE_NONE, NULL);
	gtk_text_buffer_create_tag (rt->tab.buffer, "link-active", "foreground", "blue",
		"underline", PANGO_UNDERLINE_SINGLE, NULL); */

	GtkTextIter start;
	gtk_text_buffer_get_start_iter (rt->buffer, &start);
	rt->mark = gtk_text_buffer_create_mark (rt->buffer, NULL, &start, FALSE); //scroll-helper at start

	//attach options
	rt->opt_wrap = e2_option_attach_value_changed ("output-wrap-mode",
		GTK_WIDGET (rt->text), (HookFunc)_e2_output_set_op_wrap_hook, rt);

	gtk_widget_show (rt->scroll);
	return rt->scroll;
}
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
/**
@brief clear text buffer of notebook tab associated with @a rt
This assumes BGL is closed
@param rt tab runtime data struct

@return
*/
static void _e2_output_clear_buffer (E2_OutputTabRuntime *rt)
{
	//order of things here is to minimise risk when clearing during an ongoing print operation
	GtkTextTagTable *table = gtk_text_buffer_get_tag_table (rt->buffer);
	GtkTextBuffer *buffer = gtk_text_buffer_new (table);
	GtkTextIter start;
	gtk_text_buffer_get_start_iter (buffer, &start);
	GtkTextMark *mark = gtk_text_buffer_create_mark (buffer, NULL, &start, FALSE); //scroll-helper at start
	WAIT_FOR_EVENTS
	gtk_text_view_set_buffer (rt->text, buffer);
	rt->buffer = buffer;
	rt->mark = mark;
	g_atomic_int_set (&rt->onscreen, 1);
	g_object_unref (G_OBJECT (buffer));
#ifdef E2_OUTPUTSTYLES
	//style-tags hash retained, in case of re-use
	if (rt->styles != NULL)
	{
		g_hash_table_destroy (rt->styles);
		rt->styles = NULL;
	}
#endif
}
/**
@brief set or clear detached-related data for tab whose widget is @a child

@param child the notebook tab widget
@param dest_notebook the notebook into which a moved tab will go, NULL = app.outbook

@return
*/
static void _e2_output_tab_set_detached_state (GtkWidget *child, GtkWidget *dest_notebook)
{
	gboolean attaching;
	GtkWidget *window;

	attaching = (dest_notebook == NULL || g_object_get_data (G_OBJECT (dest_notebook), "e2-output-book") != NULL);
	if (attaching)	//moving to main notebook
		window = NULL;
	else //moving from main notebook or some other drop window
	{
		window = gtk_widget_get_toplevel (dest_notebook);
#ifdef USE_GTK2_18
		if (!gtk_widget_is_toplevel (window))
#else
		if (!GTK_WIDGET_TOPLEVEL (window))
#endif
		{
			//FIXME
			printd (DEBUG, "can't find top window for moved tab");
			return;
		}
	}

	if (child == app.tab.scroll)
	{
		app.tab.detached = !attaching;
		app.tab.dropwindow = window;
	}
	GList *member;
	for (member = app.tabslist; member != NULL; member = member->next)
	{
		if (((E2_OutputTabRuntime *)member->data)->scroll == child)
		{
			((E2_OutputTabRuntime *)member->data)->detached = !attaching;
			printd (DEBUG, "detached-flag of tab %d set %s",
				((E2_OutputTabRuntime *)member->data)->labelnum, (attaching) ? "FALSE":"TRUE");
			((E2_OutputTabRuntime *)member->data)->dropwindow = window;
			if (attaching && dest_notebook != NULL)
			{
				((E2_OutputTabRuntime *)member->data)->book = dest_notebook;
				if (child == app.tab.scroll) app.tab.book = dest_notebook;
			}
			break;
		}
	}
}
/**
@brief move tab whose widget is @a child from @a newbook to @a oldbook

@param child tab widget
@param frombook notebook from which the tab will be removed
@param tobook notebook to which the tab will be appended

@return
*/
static void _e2_output_tab_move (GtkWidget *child,
	GtkNotebook *frombook, GtkNotebook *tobook)
{
	GtkWidget *tab_label, *menu_label;
	gboolean tab_expand, tab_fill;	//, reorderable, detachable;
#ifndef USE_GTK3_0
	guint tab_pack;
#endif
	//this is essentially the same process that gtk uses
	g_object_ref (G_OBJECT (child));
	tab_label = gtk_notebook_get_tab_label (frombook, child);
	if (tab_label)
		g_object_ref (G_OBJECT (tab_label));
	menu_label = gtk_notebook_get_menu_label (frombook, child);
	if (menu_label)
		g_object_ref (G_OBJECT (menu_label));

	gtk_container_child_get (GTK_CONTAINER (frombook), child,
		"tab-expand", &tab_expand,
		"tab-fill", &tab_fill,
#ifndef USE_GTK3_0
		"tab-pack", &tab_pack,
#endif
//		"reorderable", &reorderable,
//		"detachable", &detachable,
		NULL);

	gtk_container_remove (GTK_CONTAINER (frombook), child);
	gtk_notebook_append_page_menu (tobook, child, tab_label, menu_label);

	gtk_container_child_set (GTK_CONTAINER (tobook), child,
#ifndef USE_GTK3_0
		"tab-pack", tab_pack,
#endif
		"tab-expand", tab_expand,
		"tab-fill", tab_fill,
		"reorderable", TRUE,	//reorderable,
		"detachable", TRUE,	//detachable,
		NULL);

	g_object_unref (G_OBJECT (child));
	if (tab_label)
		g_object_unref (G_OBJECT (tab_label));
	if (menu_label)
		g_object_unref (G_OBJECT (menu_label));

	if (child == app.tab.scroll)
	{	//this is the default tab
		gtk_notebook_set_current_page (tobook, -1);
	}
	//update detached-data for the tab
	_e2_output_tab_set_detached_state (child, GTK_WIDGET (tobook));
}
#endif //def E2_TABS_DETACH

  /*********************/
 /***** callbacks *****/
/*********************/
/* *
@brief save selected output-pane text

@param menuitem UNUSED the selected widget, or NULL
@param rt runtime struct to work on

@return
*/
/*static void _e2_output_savesel_cb (GtkWidget *menuitem,	E2_OutputTabRuntime *rt)
{
	NEEDCLOSEBGL
	e2_edit_dialog_save_selected (rt->buffer,
#ifdef E2_VFS
	NULL,	//local namespace assumed
#endif
	app.main_window);
	NEEDOPENBGL
} */
/**
@brief edit output-pane-tab text

@param menuitem UNUSED the activated widget, or NULL
@param rt data struct for the tab

@return
*/
static void _e2_output_edit_cb (GtkMenuItem *menuitem, E2_OutputTabRuntime *rt)
{
	if (rt == NULL || !GTK_IS_TEXT_VIEW (rt->text) || !GTK_IS_TEXT_BUFFER (rt->buffer))
		return;
	//editing an empty buffer will cause a freeze, so we fake some content...
	GtkTextIter start, end;
	NEEDCLOSEBGL
	gtk_text_buffer_get_bounds (rt->buffer, &start, &end);
	if (gtk_text_iter_equal (&start, &end))
		e2_output_print (rt, " ", NULL, FALSE, NULL);

	e2_edit_dialog_create (NULL, rt->buffer);
	NEEDOPENBGL
}
/**
@brief handle an output-pane tab change
This is callback for the notebook's "switch-page" signal
Essentially, tab-specific data are swapped between stack and heap space,
and pointers for affected running commands are adjusted accordingly
@param notebook the notebook widget
@param page UNUSED (GTK2=UNDOCUMENTED STRUCT, GTK3=page widget) data for notebook page which is now focused
@param page_num the 0-based index of the new page
@param data UNUSED pointer to data specified when callback was connected

@return
*/
static void _e2_output_tabchange_cb (GtkNotebook *notebook,
#ifdef USE_GTK3_0
	GtkWidget *page,
#else
	GtkNotebookPage *page,
#endif
	guint page_num, gpointer data)
{
	GtkWidget *child = gtk_notebook_get_nth_page (notebook, page_num);
	E2_OutputTabRuntime *newtab = child == NULL ? NULL :
		g_object_get_data (G_OBJECT (child), "e2-output-tab");
	if (newtab == NULL || curr_tab == NULL) return;
	/* An inactive notebook may select its first page while being shown. */
	if (newtab->book != app.outbook && !gtk_widget_get_mapped (GTK_WIDGET (notebook))) return;
#ifdef E2_VTE
	if (gtk_widget_get_mapped (GTK_WIDGET (notebook))) e2_terminal_select_output (newtab->book);
#endif
	if (newtab == curr_tab) return;
	NEEDCLOSEBGL
	*curr_tab = app.tab;
	app.tab = *newtab;
	curr_tab = newtab;
	app.outbook = newtab->book;
	e2_command_retab_children (&app.tab, curr_tab);
	NEEDOPENBGL
}
void e2_output_select_notebook (GtkWidget *book)
{
	if (book == NULL) return;
	app.outbook = book;
	gint page = gtk_notebook_get_current_page (GTK_NOTEBOOK (book));
	if (page < 0) page = 0;
#ifdef E2_VTE
	page = 0; //native commands always target the log, even with a terminal selected
#endif
	_e2_output_tabchange_cb (GTK_NOTEBOOK (book), NULL, page, NULL);
}
void e2_output_merge_notebooks (GtkWidget *source, GtkWidget *destination)
{
#ifdef E2_VTE
	GtkWidget *page = gtk_notebook_get_nth_page (GTK_NOTEBOOK (destination), 0);
	E2_OutputTabRuntime *target = g_object_get_data (G_OBJECT (page), "e2-output-tab");
	if (target == NULL) return;
	/* Consolidate before removing any old pages. Commands retain a live output
	 * destination, and GTK's rich-text transfer preserves existing log styles. */
	if (curr_tab != NULL) *curr_tab = app.tab;
	if (curr_tab != target && curr_tab != NULL && curr_tab->book == source)
		e2_output_select_notebook (destination);
	g_signal_handlers_block_by_func (source, _e2_output_tabchange_cb, NULL);
	GList *link = app.tabslist;
	while (link != NULL)
	{
		GList *next = link->next;
		E2_OutputTabRuntime *tab = link->data;
		if (tab != target && tab->book == source)
		{
			GtkTextIter start, end, insert;
			gtk_text_buffer_get_bounds (tab->buffer, &start, &end);
			if (!gtk_text_iter_equal (&start, &end))
			{
				gtk_text_buffer_get_end_iter (target->buffer, &insert);
				gtk_text_buffer_insert (target->buffer, &insert, _("\n--- Merged command log ---\n"), -1);
				GdkAtom format = gtk_text_buffer_register_serialize_tagset (tab->buffer, NULL);
				gtk_text_buffer_register_deserialize_tagset (target->buffer, NULL);
				gtk_text_buffer_deserialize_set_can_create_tags (target->buffer, format, TRUE);
				gsize length;
				guint8 *bytes = gtk_text_buffer_serialize (tab->buffer, tab->buffer, format, &start, &end, &length);
				if (!gtk_text_buffer_deserialize (target->buffer, target->buffer, format, &insert, bytes, length, NULL))
				{
					gchar *text = gtk_text_buffer_get_text (tab->buffer, &start, &end, FALSE);
					gtk_text_buffer_insert (target->buffer, &insert, text, -1);
					g_free (text);
				}
				g_free (bytes);
			}
			e2_command_retab2_children (tab, target);
			app.tabslist = g_list_delete_link (app.tabslist, link);
			app.tabcount--;
			gtk_widget_destroy (tab->scroll);
			g_free (tab->origin_lastime);
#ifdef E2_OUTPUTSTYLES
			if (tab->style_tags != NULL) g_hash_table_destroy (tab->style_tags);
			if (tab->styles != NULL) g_hash_table_destroy (tab->styles);
#endif
			DEALLOCATE (E2_OutputTabRuntime, tab);
		}
		link = next;
	}
	g_signal_handlers_unblock_by_func (source, _e2_output_tabchange_cb, NULL);
#else
	if (source == destination) return;
	*curr_tab = app.tab;
	g_signal_handlers_block_by_func (source, _e2_output_tabchange_cb, NULL);
	g_signal_handlers_block_by_func (destination, _e2_output_tabchange_cb, NULL);
	guint number = 0;
	GList *link;
	for (link = app.tabslist; link != NULL; link = link->next)
	{
		E2_OutputTabRuntime *tab = link->data;
#ifdef USE_GTK2_10
		if (tab->book == destination) number = MAX (number, tab->labelnum);
#endif
	}
	for (link = app.tabslist; link != NULL; link = link->next)
	{
		E2_OutputTabRuntime *tab = link->data;
		if (tab->book != source) continue;
		tab->book = destination;
		number++;
#ifdef USE_GTK2_10
		tab->labelnum = number;
#endif
		GtkWidget *parent = gtk_widget_get_parent (tab->scroll);
		GtkWidget *label = gtk_notebook_get_tab_label (GTK_NOTEBOOK (parent), tab->scroll);
		gchar *text = g_strdup_printf ("%u", number);
		gtk_label_set_text (GTK_LABEL (label), text);
		g_free (text);
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
		if (tab->detached) continue; //its attach action now returns to destination
#endif
		g_object_ref (tab->scroll);
		g_object_ref (label);
		gtk_container_remove (GTK_CONTAINER (source), tab->scroll);
		gtk_notebook_append_page (GTK_NOTEBOOK (destination), tab->scroll, label);
#ifdef USE_GTK2_10
		gtk_notebook_set_tab_reorderable (GTK_NOTEBOOK (destination), tab->scroll, TRUE);
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
		gtk_notebook_set_tab_detachable (GTK_NOTEBOOK (destination), tab->scroll, TRUE);
#endif
#endif
		g_object_unref (label);
		g_object_unref (tab->scroll);
	}
	gtk_notebook_set_show_tabs (GTK_NOTEBOOK (destination), TRUE);
	g_signal_handlers_unblock_by_func (source, _e2_output_tabchange_cb, NULL);
	g_signal_handlers_unblock_by_func (destination, _e2_output_tabchange_cb, NULL);
	app.tab = *curr_tab;
#endif
}
void e2_output_show_log_menu (GtkWidget *book, GtkWidget *anchor)
{
	e2_output_select_notebook (book);
	_e2_output_show_context_menu (GTK_WIDGET (app.tab.text), 0,
		gtk_get_current_event_time (), &app.tab, anchor);
}
void e2_output_destroy_notebook (GtkWidget *book, GtkWidget *replacement)
{
	/* Running commands keep a valid destination when their main tab closes. */
	GtkWidget *page = gtk_notebook_get_nth_page (GTK_NOTEBOOK (replacement), 0);
	E2_OutputTabRuntime *target = g_object_get_data (G_OBJECT (page), "e2-output-tab");
	g_signal_handlers_block_by_func (book, _e2_output_tabchange_cb, NULL);
	GList *link = app.tabslist;
	while (link != NULL)
	{
		GList *next = link->next;
		E2_OutputTabRuntime *tab = link->data;
		if (tab->book == book)
		{
			e2_command_retab2_children (tab, target);
			app.tabslist = g_list_delete_link (app.tabslist, link);
			app.tabcount--;
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
			GtkWidget *parent = gtk_widget_get_parent (tab->scroll);
			if (tab->detached && parent != NULL)
				g_signal_handlers_block_by_func (parent, _e2_output_tabchange_cb, NULL);
#endif
			gtk_widget_destroy (tab->scroll);
			g_free (tab->origin_lastime);
#ifdef E2_OUTPUTSTYLES
			if (tab->style_tags != NULL) g_hash_table_destroy (tab->style_tags);
			if (tab->styles != NULL) g_hash_table_destroy (tab->styles);
#endif
			DEALLOCATE (E2_OutputTabRuntime, tab);
		}
		link = next;
	}
	gtk_widget_destroy (book);
}
/* *
@brief process an 'intercepted' double-click on the output pane
This handles 'activated' text in the output pane.

@param rt runtime struct for the pane

@return TRUE if the press was handled
*/
/*static gboolean _e2_output_activated_cb (E2_OutputTabRuntime *rt)
{
	printd (DEBUG, "output activated cb");
	GtkTextIter start, end;
	NEEDCLOSEBGL
	if (gtk_text_buffer_get_selection_bounds (rt->buffer, &start, &end))
	{
		gchar *seltext = gtk_text_buffer_get_text (rt->buffer, &start, &end, FALSE);
		printd (DEBUG, "output text is %s", seltext);
		_e2_output_open_text (seltext, TRUE);
		NEEDOPENBGL
		g_free (seltext);
//BAD - this locks text DnD on
//		output_activated = TRUE;	//prevent normal button-release handling
		return TRUE;	//block internal click handling
	}
	NEEDOPENBGL
	printd (DEBUG, "nothing selected in output");
//	output_activated = FALSE;	//allow normal button-release handling
	return FALSE;
}
*/
# ifdef E2_PTRGESTURES
/* *
@brief process mouse button-release in the output pane
This is to block default handling of modified events, so that gestures etc are
not interfered with
@param textview the widget where the click happened
@param event gdk event data struct
@param user_data UNUSED pointer specified when cb was connected

@return TRUE if modifier key(s) were pressed
*/
/*BUGGY
static gboolean _e2_output_button_filter_cb (GtkWidget *textview,
	GdkEventButton *event, gpointer user_data)
{
	return ((event->state & E2_MODIFIER_MASK) != 0);
}
*/
#endif
/**
@brief process mouse button-press in the output pane

1/L = focus, 2/M = hide, 3/R = context menu
<Ctrl>L = open
This also detects left-button double-clicks (for which there is no API)
and performs an open if relevant

@param textview the widget where the click happened
@param event gdk event data struct
@param rt runtime struct to work on

@return TRUE if the signal has been handled here
*/
static gboolean _e2_output_button_press_cb (GtkWidget *textview,
	GdkEventButton *event, E2_OutputTabRuntime *rt)
{
/*	GtkTextWindowType wtype = gtk_text_view_get_window_type (
		GTK_TEXT_VIEW (textview), event->window);
	if (wtype != GTK_TEXT_WINDOW_TEXT)
		return FALSE;
*/
	printd (DEBUG, "output button press cb");
	gboolean retval = FALSE;
	NEEDCLOSEBGL
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
	//just changing notebook page is not sufficient to set current tab when
	//there's > 1 notebook
	if (event->type == GDK_BUTTON_PRESS)
	{
		if (rt != curr_tab)
		{
			//swap with mimimum race-risk ...
			*curr_tab = app.tab;	//backup current tab's data from stack to heap
			app.tab = *rt;	//get the replacement stuff into stackspace
			curr_tab = rt;
			app.outbook = rt->book;
			//adjust all relevant child foreground-tab pointers to/from the stacked tab data
			e2_command_retab_children (&app.tab, curr_tab);
			printd (DEBUG, "output tab change, new current-tab ID is %d", curr_tab->labelnum);
		}
	}
#endif
	E2_OutputTabRuntime *rrt = (rt == curr_tab) ? &app.tab : rt;
	/*for double-clicks, the callback sequence is:
	1, then another < click interval, then 1 more with 0 click interval
	for triple-clicks, the callback sequence is:
	1, then 2 * last 2 of double click sequence = 5 total
	The 0-click interval clicks are of type GDK_2BUTTON_PRESS or
	GDK_3BUTTON_PRESS as appropriate
	*/
	if (event->button == 1 && event->type == GDK_BUTTON_PRESS //no multi-click
#ifdef E2_MOUSECUSTOM
		&& (event->state & E2_MODIFIER_MASK) == 0
#endif
		)
	{
		//logged as positions, iters don't survive a change of the text between the clicks
		static GtkTextBuffer *select_buffer = NULL;	//NULL if nothing was selected
		static gint select_start, select_end;
		GtkTextIter start, end;
		extern guint click_interval;
		static guint32 last_event_time = 0;
		guint32 interval;

#ifndef E2_MOUSECUSTOM
		if (event->state & GDK_CONTROL_MASK)
		{
			gchar *text = _e2_output_get_item_at_pointer (event->x, event->y, rrt, TRUE);
			if (text != NULL)
			{
				_e2_output_open_text (text, TRUE);
				g_free (text);
				NEEDOPENBGL
				return TRUE; //CHECKME FALSE if open_text failed ?
			}
		}
#endif
		interval = event->time - last_event_time;
		last_event_time = event->time;
//		printd (DEBUG, "output button press interval %d", interval);
		//we don't want to repeat the action, if there was a double/triple click
		if (interval >= click_interval)
		{

//			output_activated = FALSE;	//reinstate normal release handling
			//because a selection will be cleared by thge normal release
			//callback, note what is selected in case it's a double-click
			if (gtk_text_buffer_get_selection_bounds (rrt->buffer, &start, &end))
			{
				select_buffer = rrt->buffer;
				select_start = gtk_text_iter_get_offset (&start);
				select_end = gtk_text_iter_get_offset (&end);
			}
			else
				select_buffer = NULL;
/*			//CHECKME is this sensible ?? it does not focus the commandline
			gchar *action_name = g_strconcat (_A(1),".",_A(50),NULL);  //_("command.focus")
			OPENBGL
			e2_action_run_simple (action_name, textview);
			CLOSEBGL
			g_free (action_name);
*/
			//focus the output tab if it's not going to be hidden
			if (!e2_option_bool_get_direct (app.output.opt_hide_on_focus_out)
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
				|| rrt->detached
#endif
				)
				gtk_widget_grab_focus (textview);
		}
		else
		{
			//reselect what was de-selected by the intervening release callback,
			//ready for the next press callback (type GDK_2BUTTON_PRESS etc)
			if (select_buffer == rrt->buffer)
			{
				gtk_text_buffer_get_iter_at_offset (select_buffer, &start, select_start);
				gtk_text_buffer_get_iter_at_offset (select_buffer, &end, select_end);
				gtk_text_buffer_select_range (select_buffer, &start, &end);
			}
			select_buffer = NULL;
		}
	}
#ifndef E2_MOUSECUSTOM
	else if (event->button == 1 &&
	//		(
			event->type == GDK_2BUTTON_PRESS //|| event->type == GDK_3BUTTON_PRESS)
			)
	{
		printd (DEBUG, "output button press event type %d", event->type);
		gchar *text = _e2_output_get_item_at_pointer (event->x, event->y, rrt, TRUE);
		if (text != NULL)
		{
			retval = _e2_output_open_text (text, TRUE);
			g_free (text);
//			if (retval) retval = _e2_output_activated_cb (rrt);
		}
		//FIXME stop the selected text from being de-selected in the
		//button-release callback - but we can't just block that !!
	}
	else if (event->button == 2
# if defined(E2_TABS_DETACH) && !defined(E2_VTE)
		&& !rrt->detached
# endif
		&& event->state & GDK_CONTROL_MASK )	//differentiate from default gtk btn2 behaviour
	{
		e2_window_output_hide (NULL, NULL, NULL);
		retval = TRUE;
	}
#endif //ndef E2_MOUSECUSTOM
	else if (event->button == 3)
	{
		if ((event->state & E2_MODIFIER_MASK) == 0)
		{
			_e2_output_show_context_menu (textview, 3, event->time, rrt, NULL);
			retval = TRUE;
		}
	}
	NEEDOPENBGL
	return retval;
}
/**
@brief process mouse button-release in the output pane

This is essentially to re-select text which is de-selected by
the standard release callback

@param textview the widget where the release happened
@param event gdk event data struct
@param rt runtime struct to work on

@return TRUE if the signal has been handled
*/
/*static gboolean _e2_output_button_release_cb (GtkWidget *textview,
	GdkEventButton *event, E2_OutputTabRuntime *rt)
{
	printd (DEBUG, "output button release cb");
	return FALSE;
	E2_OutputTabRuntime *rrt = (rt == curr_tab) ? &app.tab : rt;
	NEEDCLOSEBGL
	gtk_text_buffer_select_range (rrt->buffer, &start, &end);
	NEEDOPENBGL
	return TRUE;
} */
/**
@brief process menu-key press in the output pane

@param widget the textview widget where the press happened
@param rt output runtime struct to work on

@return TRUE, as the signal is always handled
*/
static gboolean _e2_output_popup_menu_cb (GtkWidget *widget, E2_OutputTabRuntime *rt)
{
	E2_OutputTabRuntime *rrt = (rt == curr_tab) ? &app.tab : rt;
	guint32 event_time = gtk_get_current_event_time ();
	NEEDCLOSEBGL
	_e2_output_show_context_menu (widget, 0, event_time, rrt, NULL);
	NEEDOPENBGL
	return TRUE;
}
/**
@brief Determine whether the buffer end-mark is visible in its output pane-tab, after manual change to the vertical adjustment

This is a callback for manual changes to the output textview vertical adjustment

@param adjust UNUSED the vertical adjustment for the textview
@param rt data struct for the output pane

@return
*/
static void _e2_output_scrolled_cb (GtkAdjustment *adjust, E2_OutputTabRuntime *rt)
{
	//use active-tab data when relevant
	E2_OutputTabRuntime *rrt = (rt == curr_tab) ? &app.tab : rt;

	//FIXME make this faster - local copy of the option value ?
	GtkTextIter iter;
	if (e2_option_bool_get_direct (app.output.opt_jump_end))
		//scrolling only when new output belongs to the last context in the textbuffer
		gtk_text_buffer_get_end_iter (rrt->buffer, &iter);
	else
		gtk_text_buffer_get_iter_at_mark (rrt->buffer, &iter, rrt->mark);

#ifdef DEBUG_MESSAGES
	gint old = g_atomic_int_get (&rrt->onscreen);
#endif
	_e2_output_iter_check_visible (rrt, &iter);
#ifdef DEBUG_MESSAGES
	if (g_atomic_int_get (&rrt->onscreen) == 0)
	{
		if (old == 1)
			printd (NOTICE, "not following anymore");
	}
	else // == 1
		if (old == 0)
			printd (NOTICE, "following again");
#endif
}
/*
static gboolean test_cb (GtkWidget *widget, GdkEventMotion *event)
{
	if (event->is_hint)
	{
		gint x, y;
		gpointer pos;

		NEEDCLOSEBGL
#ifdef USE_GTK3_0
		pos = gdk_window_get_device_position (event->window, event->device,
				&x, &y, NULL);
#else
		pos = gdk_window_get_pointer (event->window, &x, &y, NULL);
#endif
		NEEDOPENBGL
		//CHECKME pos = NULL check may be irrelevant
		if (pos != NULL)
			printd (DEBUG, "x: %d y: %d", x, y);
	}
	else
	{
		printd (DEBUG, "x: %lf y: %lf", event->x, event->y);
	}
	return FALSE;
}
*/

/**
@brief perform copy

@param menuitem UNUSED the selected widget, or NULL
@param rt runtime struct to work on

@return
*/
static void _e2_output_copy_cb (GtkMenuItem *menuitem,
	E2_OutputTabRuntime *rt)
{
	NEEDCLOSEBGL
	GtkClipboard *cb = gtk_clipboard_get (GDK_SELECTION_CLIPBOARD);
	gtk_text_buffer_copy_clipboard (rt->buffer, cb);
	NEEDOPENBGL
}

#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
static void _e2_output_tabattach_cb (GtkMenuItem *menuitem, E2_OutputTabRuntime *rt)
{
	GtkNotebook *newbook = GTK_NOTEBOOK (gtk_bin_get_child (GTK_BIN (rt->dropwindow)));
	NEEDCLOSEBGL
	_e2_output_tab_move (rt->scroll, newbook, GTK_NOTEBOOK (rt->book));
	NEEDOPENBGL
}

static void _e2_output_clear_cb (GtkMenuItem *menuitem, E2_OutputTabRuntime *rt)
{
	NEEDCLOSEBGL
	_e2_output_clear_buffer (rt);
	NEEDOPENBGL
}
/**
@brief process a tab being dragged
This is called for second and later drops onto a tabdrop window and for all
drops back onto the output-pane main notebook
Page-widget properties are not changed when the page is dragged
@param dest_notebook the notebook to which a tab is being dragged
@param context drag context data
@param x X coordinate where the drop happens
@param y Y coordinate where the drop happens
@param sel_data the received data
@param info the info registered for the target in target_table2
@param time timestamp at which the data was received
@param user_data UNUSED data specified when the callback was connected

@return
*/
static void _e2_output_tabdrag_data_received_cb (
	GtkWidget        *dest_notebook,
	GdkDragContext   *context,
	gint              x,
	gint              y,
	GtkSelectionData *sel_data,
	guint             info,
	guint             time,
	gpointer          user_data)
{
	printd (DEBUG, "_e2_output_tab_drag_data_received_cb");
	gboolean success;
	NEEDCLOSEBGL
#ifdef USE_GTK2_14
	if (gtk_selection_data_get_length(sel_data) > 0)
#else
	if (sel_data->length > 0)
#endif
	{
		GtkWidget *source_notebook = gtk_drag_get_source_widget (context);
#ifdef USE_GTK2_14
		GtkWidget *child = *(GtkWidget **) gtk_selection_data_get_data (sel_data);
#else
		GtkWidget *child = *(GtkWidget **)sel_data->data;
#endif
		if (source_notebook == dest_notebook)
		{
//			printd (DEBUG, "trying to drag to same place");
			success = FALSE;
		}
		else if (g_object_get_data (G_OBJECT (source_notebook), "e2-output-book") != NULL
			&& gtk_notebook_get_n_pages (GTK_NOTEBOOK (source_notebook)) == 1)
		{	//prevent dragging the only output-pane tab
//			printd (DEBUG, "trying to drag last output tab");
			success = FALSE;
		}
		else
		{
			success = TRUE;
			_e2_output_tab_set_detached_state (child, dest_notebook);
			//prevent changes of default tab, by block here
			//(WAS unblock in tab-removed cb, but that spits error - seems
			//that gtk unblocks this all by itself !
			g_signal_handlers_block_by_func (G_OBJECT (source_notebook),
				_e2_output_tabchange_cb, NULL);
		}
	}
	else
		success = FALSE;
#ifdef USE_GTK3_0
//CHECKME nothing available for changing target
#else
	if (!success)
		sel_data->target = GDK_NONE;
#endif

	gtk_drag_finish (context, success, FALSE, time);

	NEEDOPENBGL
}
/**
@brief cleanup when a tab-drop window becomes empty
This is a callback for the "page-removed" signal on @a notebook
@param notebook the affected notebook
@param child UNUSED the widget for the removed page
@param page_num UNUSED the child page number
@param window the parent window for @a notebook

@return
*/
static void _e2_output_tabgone_cb (GtkNotebook *notebook, GtkWidget *child,
	guint page_num, GtkWidget *window)
{
	printd (DEBUG, "_e2_output_tabgone_cb");
	if (window != app.main_window &&
		gtk_notebook_get_n_pages (notebook) == 0)
	{
		NEEDCLOSEBGL
		gtk_widget_destroy (window);
		NEEDOPENBGL
	}
/* this generates warning - seems as if gtk already unblocked the thing
	else
		//revert the block added when the drag was in progress
		g_signal_handlers_unblock_by_func (G_OBJECT (notebook),
			_e2_output_tabchange_cb, NULL);
*/
}
/**
@brief cleanup when closing a tab-drop window
This moves the tab(s) in the closing window back to the output-pane notebook
@param window the window being closed
@param event UNUSED event data struct
@param data UNUSED data specified when callback was connected

@return FALSE to allow event to propogate
*/
static gboolean _e2_output_tabrestore_cb (GtkWidget *window, GdkEvent *event,
	gpointer data)
{
	printd (DEBUG, "_e2_output_tabrestore_cb ()");
	gint j;
	NEEDCLOSEBGL
	GtkNotebook *newbook = GTK_NOTEBOOK (gtk_bin_get_child (GTK_BIN (window)));
	if (newbook != NULL && (j = gtk_notebook_get_n_pages (newbook)) > 0)
	{
		//prevent sequential tab-changes during the cleanout process
		g_signal_handlers_disconnect_by_func ((gpointer)newbook,
			_e2_output_tabchange_cb, NULL);
		//no need to go back and check for empty book
		g_signal_handlers_disconnect_by_func ((gpointer)newbook,
			_e2_output_tabgone_cb, window);
		GtkWidget *defchild = app.tab.scroll;	//remember which page is default now
		gint i;
		for (i = 0; i < j; i++)
		{
			GtkWidget *child = gtk_notebook_get_nth_page (newbook, 0);
			E2_OutputTabRuntime *tab = g_object_get_data (G_OBJECT (child), "e2-output-tab");
			_e2_output_tab_move (child, newbook, GTK_NOTEBOOK (tab->book));
		}
		//reset the default page in the destination book
		gint indx = gtk_notebook_page_num (GTK_NOTEBOOK (app.outbook), defchild);
		if (indx != -1)
		{
			g_signal_handlers_block_by_func (G_OBJECT (app.outbook),
				_e2_output_tabchange_cb, NULL);
			gtk_notebook_set_current_page (GTK_NOTEBOOK (app.outbook), indx);
			g_signal_handlers_unblock_by_func (G_OBJECT (app.outbook),
				_e2_output_tabchange_cb, NULL);
		}
	}
	NEEDOPENBGL
	return FALSE;
}
/**
@brief when a mouse-button is pressed on tab "label", update current-page data if needed
This is a callback for the "grab-focus" signal on @a notebook
It's called after a tab-change, if any
@param notebook the affected notebook
@param user_data UNUSED data specified when the callback was connected

@return
*/
static void _e2_output_grab_focus_cb (GtkWidget *notebook, gpointer user_data)
{
	printd (DEBUG, "_e2_output_grab_focus_cb");
	NEEDCLOSEBGL
	gint curindx = gtk_notebook_get_current_page (GTK_NOTEBOOK (notebook));
	GtkWidget *child = gtk_notebook_get_nth_page (GTK_NOTEBOOK (notebook),
		curindx);
	GList *member;
	for (member = app.tabslist; member != NULL; member = member->next)
	{
		E2_OutputTabRuntime *tab;
		tab = (E2_OutputTabRuntime *)member->data;
		if (tab->scroll == child)
		{
			if (tab != curr_tab)
			{
				//swap with mimimum race-risk ...
				*curr_tab = app.tab;	//backup current tab's data from stack to heap
				app.tab = *tab;	//get the replacement stuff into stackspace
				curr_tab = tab;
			app.outbook = tab->book;
				//adjust all relevant child foreground-tab pointers to/from the stacked tab data
				e2_command_retab_children (&app.tab, curr_tab);
				printd (DEBUG, "output tab change, new current-tab ID is %d", tab->labelnum);
			}
			break;
		}
	}
	NEEDOPENBGL
}
//for "focus-in-event" NO USE
/*static gboolean _e2_output_focus_in_cb (GtkWidget *widget, GdkEventFocus *event,
	gpointer user_data)
{
	printd (DEBUG, "_e2_output_focus_in_cb");
	return FALSE;
}
void _e2_output_page_add_cb (GtkNotebook *notebook, GtkWidget *child,
		guint page_num, gpointer user_data)
{
	printd (DEBUG, "_e2_output_page_add_cb");
} */
/**
@brief when a detached notebook tab is dropped in an empty area, create a
window containing a notebook to receive the tab
Page-widget properties are not changed when dragged
Expects BGL closed. For gtk >= 2.12, this is a callback. For gtk 2.10, it's a
GtkNotebookWindowCreationFunc
@param source the source GtkNotebook of the drag operation
@param sw the child GtkWidget to be dropped
@param x the X coordinate where the drop happens
@param y the Y coordinate where the drop happens
@param data data specified when the arrangement was set up

@return the created GtkNotebook where the tab will be attached, or NULL to cancel the drag
*/
static GtkNotebook *_e2_output_tab_drop_new (GtkNotebook *source, GtkWidget *sw,
	gint x, gint y, gpointer data)
{
	printd (DEBUG, "_e2_output_tab_drop_new ()");
	printd (DEBUG, "name of current tab is %d", curr_tab->labelnum);

	if (gtk_notebook_get_n_pages (source) == 1)
		return NULL;	//prevent dragging of the only tab

	GtkWidget *window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
	e2_window_set_title (window, _("output tabs")); //needs BGL closed
//	gtk_window_set_role (GTK_WINDOW (window), "tabdrop");
//	gtk_window_set_wmclass (GTK_WINDOW (window), "main", BINNAME);
#ifdef E2_COMPOSIT
	e2_window_set_opacity (window, -1);
#endif
	gtk_window_set_position (GTK_WINDOW (window), GTK_WIN_POS_MOUSE);
	//restore dropped tab(s) when new window is closed
	g_signal_connect (G_OBJECT (window), "delete-event",
		G_CALLBACK (_e2_output_tabrestore_cb), NULL);

	GtkWidget *notebook = gtk_notebook_new ();
	printd (DEBUG, "new notebook widget = %x", notebook);
	gtk_container_add (GTK_CONTAINER (window), notebook);
//CRASHER gtk_drag_source_set (notebook, GDK_BUTTON1_MASK, target_table2, n_targets2,
//		GDK_ACTION_PRIVATE);
	//setup to process further tabs being dragged here
	gtk_drag_dest_set (notebook, GTK_DEST_DEFAULT_DROP, target_table2, n_targets2,
		GDK_ACTION_MOVE);
	g_signal_connect (G_OBJECT (notebook), "drag-data-received",
		G_CALLBACK (_e2_output_tabdrag_data_received_cb), NULL);	//CHECKME user_data
	//close window when all tabs dragged out or re-attached by menu-selection
	g_signal_connect (G_OBJECT (notebook), "page-removed",
		G_CALLBACK (_e2_output_tabgone_cb), window);
	//capture clicks on tab labels
	g_signal_connect (G_OBJECT (notebook), "grab-focus",
		G_CALLBACK (_e2_output_grab_focus_cb), NULL);
//	g_signal_connect (G_OBJECT (notebook), "focus-in-event",
//		G_CALLBACK (_e2_output_focus_in_cb), NULL);
//	g_signal_connect (G_OBJECT (notebook), "page-added",
//		G_CALLBACK (_e2_output_page_add_cb), NULL);
	g_signal_connect (G_OBJECT (notebook), "switch-page",
		G_CALLBACK (_e2_output_tabchange_cb), NULL);	//no data
#ifdef USE_GTK2_12DND
	//allow further dragging from this window
	//(this seems to be un-necessary here, though that may be a gtk deficiency)
	g_signal_connect (G_OBJECT (notebook), "create-window",
		G_CALLBACK (_e2_output_tab_drop_new), NULL);	//CHECKME user_data
#endif
#ifdef USE_GTK3_0
	g_signal_connect (G_OBJECT (window), "key-press-event",
		G_CALLBACK (e2_window_key_cb), GUINT_TO_POINTER(1)); //includes translation, non-NULL data to avoid disconnection during bindings setup
	g_signal_connect (G_OBJECT (window), "key-release-event",
		G_CALLBACK (e2_window_key_cb), NULL);
#else
	//arrange for translation of mod-alphabetic-keycodes from locale to ascii
	g_signal_connect (G_OBJECT (window), "key-press-event",
		G_CALLBACK (e2_utils_key_translate_cb), GUINT_TO_POINTER(1));	//non-NULL data to avoid disconnection during bindings setup
	g_signal_connect (G_OBJECT (window), "key-release-event",
		G_CALLBACK (e2_utils_key_translate_cb), NULL);
#endif
	e2_keybinding_enrol (window, _C(17), (void(*)(E2_OptionSet*))NULL);
#ifdef E2_MOUSECUSTOM
	e2_mousebinding_enrol (window, _C(17), (void(*)(E2_OptionSet*))NULL);
# ifdef E2_PTRGESTURES
	e2_mousegesture_enrol (window, _C(17), (void(*)(E2_OptionSet*))NULL);
# endif
#endif

	GtkNotebook *book = GTK_NOTEBOOK (notebook);
	gtk_notebook_popup_enable (book);
	gtk_notebook_set_scrollable (book, TRUE);
	gtk_notebook_set_show_border (book, FALSE);
	gtk_notebook_set_show_tabs (book, TRUE);

	GtkCornerType where = (GtkCornerType) e2_option_sel_get ("scrollbar-position");
#ifdef ADJACENT_TABS
	if (where == GTK_CORNER_TOP_LEFT || where == GTK_CORNER_BOTTOM_LEFT)
		gtk_notebook_set_tab_pos (book, GTK_POS_RIGHT);
	else
		gtk_notebook_set_tab_pos (book, GTK_POS_LEFT);
#else
	if (where == GTK_CORNER_TOP_LEFT || where == GTK_CORNER_BOTTOM_LEFT)
		gtk_notebook_set_tab_pos (book, GTK_POS_LEFT);
	else
		gtk_notebook_set_tab_pos (book, GTK_POS_RIGHT);
#endif
	// these 2 needed ?
//	gtk_notebook_set_tab_reorderable (book, sw, TRUE);
//	gtk_notebook_set_tab_detachable (book, sw, TRUE);
#ifdef USE_GTK2_12DND
# ifdef USE_GTK3_0
	const gchar *group = gtk_notebook_get_group_name (source);
	gtk_notebook_set_group_name (book, group);
# else
	gpointer group = gtk_notebook_get_group (source);
	gtk_notebook_set_group (book, group);
# endif
#else
	gint group_id = gtk_notebook_get_group_id (source);
	gtk_notebook_set_group_id (book, group_id);
#endif
#ifdef USE_GTK2_18
	GtkAllocation alloc;
	GtkAllocation alloc2;
	gtk_widget_get_allocation (app.main_window, &alloc);
	gtk_widget_get_allocation (app.tab.scroll, &alloc2);
#endif
	gtk_window_set_default_size (GTK_WINDOW (window),
#ifdef USE_GTK2_18
		alloc.width, alloc2.height);
#else
		app.main_window->allocation.width, app.tab.scroll->allocation.height);
#endif
	gtk_widget_show_all (window);

	//dragging has made the dragged tab "current", so we can set data for that
	app.tab.dropwindow = window;
	//set flag for tab context-menu so it shows only items relevant to separate window
	app.tab.detached = TRUE;
	printd (DEBUG, "detached-flag of tab %d set TRUE", app.tab.labelnum);
	//gtk will change the active tab in the source notebook and then the active
	//page in the dest notebook - any way to prevent the former of these ?

	return book;
}
#endif	//def E2_TABS_DETACH

  /*******************/
 /***** actions *****/
/*******************/
/**
@brief print to output pane, with default settings

Any escaped newlines are converted to real ones.

@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE
*/
static gboolean _e2_output_print_action (gpointer from, E2_ActionRuntime *art)
{
	gchar *real_message = e2_utils_str_replace ((gchar *)art->data , "\\n", "\n");
	e2_output_print (&app.tab, real_message, NULL, FALSE, NULL);
	g_free (real_message);
	return TRUE;
}
/**
@brief print help message to output pane
This expects as data a string indicating which message is to be displayed
@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE if type of help was recognised
*/
static gboolean _e2_output_help_action (gpointer from, E2_ActionRuntime *art)
{
	gchar *arg = (gchar *)art->data;
	if ((arg == NULL) || (*arg == '\0') || g_str_has_prefix (arg, _("commands")))
	{
		e2_command_output_help ();
		return TRUE;
	}
	else if (g_str_has_prefix (arg, _("keys")))	//this must be translated same as in default aliases
	{
		e2_keybinding_output_help (arg);
		return TRUE;
	}
#ifdef E2_MOUSECUSTOM
	else if (g_str_has_prefix (arg, _("buttons")))	//this must be translated same as in default aliases
	{
		e2_mousebinding_output_help (arg);
		return TRUE;
	}
#endif
	return FALSE;
}
/**
@brief move the displayed text window by @a arg 'steps'
This expects as data a string containing the no. of 'steps' to move
@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE
*/
static gboolean _e2_output_scroll_step (gpointer from, E2_ActionRuntime *art)
{
	//action data = TRUE to move down, FALSE to move up
	gboolean down = GPOINTER_TO_INT (art->action->data);
	_e2_output_scroll_helper (down, (gchar *)art->data, FALSE);
	return TRUE;
}
/**
@brief move the displayed text window by @a arg 'pages'
This expects as data a string containing the no. of 'pages' to move
@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE
*/
static gboolean _e2_output_scroll_page (gpointer from, E2_ActionRuntime *art)
{
	//action data = TRUE to move down, FALSE to move up
	gboolean down = GPOINTER_TO_INT (art->action->data);
	_e2_output_scroll_helper (down, (gchar *)art->data, TRUE);
	return TRUE;
}
/**
@brief move the displayed text window to start or end of its content

@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE
*/
static gboolean _e2_output_scroll_all (gpointer from, E2_ActionRuntime *art)
{
	E2_OutputTabRuntime *rt = &app.tab;
	g_return_val_if_fail (rt->scroll != NULL, FALSE);
	GtkAdjustment *vadj;
	vadj = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (rt->scroll));
	//action data = TRUE to move down, FALSE to move up
	gboolean down = GPOINTER_TO_INT (art->action->data);
	if (down)
		gtk_adjustment_set_value (vadj,
#ifdef USE_GTK2_14
			(gtk_adjustment_get_upper (vadj) - gtk_adjustment_get_page_size (vadj))
#else
			vadj->upper - vadj->page_size
#endif
		);
	else
		gtk_adjustment_set_value (vadj, 0.0);
	return TRUE;
}
/**
@brief clear all content of an output-pane tab

@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE
*/
static gboolean _e2_output_clear_action (gpointer from, E2_ActionRuntime *art)
{
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
	_e2_output_clear_buffer (&app.tab);
#else
	//order of things here is to handle clearing when the text buffer is being added to
	GtkTextTagTable *table = gtk_text_buffer_get_tag_table (app.tab.buffer);
	GtkTextBuffer *buffer = gtk_text_buffer_new (table);
	GtkTextIter start;
	gtk_text_buffer_get_start_iter (buffer, &start);
	GtkTextMark *mark = gtk_text_buffer_create_mark (buffer, NULL, &start, FALSE);
	WAIT_FOR_EVENTS
	gtk_text_view_set_buffer (app.tab.text, buffer);

	app.tab.buffer = buffer;
	app.tab.mark = mark;
	g_atomic_int_set (&app.tab.onscreen, 1);
	g_object_unref (G_OBJECT (buffer));
# ifdef E2_OUTPUTSTYLES
	//unfinished styling belongs to the replaced text
	if (app.tab.styles != NULL)
	{
		g_hash_table_destroy (app.tab.styles);
		app.tab.styles = NULL;
	}
# endif
#endif
	*(curr_tab) = app.tab; //listed tab data needs the updated values too
	return TRUE;
}
/**
@brief create another output pane tab, and go there

@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE
*/
static gboolean _e2_output_tab_add (gpointer from, E2_ActionRuntime *art)
{
#ifdef E2_VTE
	return FALSE; //the tools notebook has one permanent command log
#else
	E2_OutputTabRuntime *tab = ALLOCATE0 (E2_OutputTabRuntime);
	CHECKALLOCATEDWARN (tab, return FALSE;)
	tab->book = app.outbook;
	GtkWidget *sw = _e2_output_create_view (tab);
	GtkWidget *wid;
#ifdef USE_GTK2_10
	//there may be gaps in the tab labels
	//and for gtk >= 2.10, tabs can be in any order or in another notebook,
	//so check all tabs to find the last one and bump its label
	gint lablid, new = 1;
	GList *member;
	for (member = app.tabslist; member != NULL; member = member->next)
	{
		if (((E2_OutputTabRuntime *)member->data)->book != app.outbook) continue;
		lablid = ((E2_OutputTabRuntime *)member->data)->labelnum;
		if (lablid >= new)
			new = lablid + 1;
	}
	tab->labelnum = new;	//remember, for later searching
#else
	wid = gtk_notebook_get_nth_page (GTK_NOTEBOOK (app.outbook), -1);
	const gchar *labtxt = gtk_notebook_get_tab_label_text (GTK_NOTEBOOK (app.outbook), wid);
	gint new = atoi (labtxt) + 1;
#endif
	gchar *txt = g_strdup_printf ("%d", new);	//no translation
	wid = gtk_label_new (txt);
	g_free (txt);
	gtk_notebook_append_page (GTK_NOTEBOOK (app.outbook), sw, wid);
#ifdef USE_GTK2_10
	gtk_notebook_set_tab_reorderable (GTK_NOTEBOOK (app.outbook), sw, TRUE);
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
	gtk_notebook_set_tab_detachable (GTK_NOTEBOOK (app.outbook), sw, TRUE);
#endif
#endif
	app.tabslist = g_list_append (app.tabslist, tab);
	app.tabcount++;	//log, for cache
	if (gtk_notebook_get_n_pages (GTK_NOTEBOOK (app.outbook)) == 2)	//doesn't matter where the tabs are
		gtk_notebook_set_show_tabs (GTK_NOTEBOOK (app.outbook), TRUE);
	//focus the new tab
#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
	new = gtk_notebook_get_n_pages (GTK_NOTEBOOK (app.outbook));
	gtk_notebook_set_current_page (GTK_NOTEBOOK (app.outbook), new-1);
#else
	gtk_notebook_set_current_page (GTK_NOTEBOOK (app.outbook), -1);
#endif
	return TRUE;
#endif
}
/**
@brief remove currently focused output pane tab
This may be called from a keybinding or context menu item
Essentially, tab-specific data are swpped between stack and heap space,
and pointers for affected running commands are adjusted accordingly
@param from the button, menu item etc which was activated
@param art action runtime data

@return TRUE if the removal was done
*/
static gboolean _e2_output_tab_remove (gpointer from, E2_ActionRuntime *art)
{
#ifdef E2_VTE
	return FALSE;
#else
	GtkNotebook *book = GTK_NOTEBOOK (app.outbook);
	gint count = gtk_notebook_get_n_pages (book);
	if (count <= 1) return FALSE;
	gint index = gtk_notebook_get_current_page (book);
	GtkWidget *child = gtk_notebook_get_nth_page (book, index);
	E2_OutputTabRuntime *tab = g_object_get_data (G_OBJECT (child), "e2-output-tab");
	gint next = index == 0 ? 1 : index - 1;
	gtk_notebook_set_current_page (book, next);
	e2_output_select_notebook (GTK_WIDGET (book));
	e2_command_retab2_children (tab, curr_tab);
	app.tabslist = g_list_remove (app.tabslist, tab);
	app.tabcount--;
	gtk_container_remove (GTK_CONTAINER (book), child);
	g_free (tab->origin_lastime);
#ifdef E2_OUTPUTSTYLES
	if (tab->style_tags != NULL) g_hash_table_destroy (tab->style_tags);
	if (tab->styles != NULL) g_hash_table_destroy (tab->styles);
#endif
	DEALLOCATE (E2_OutputTabRuntime, tab);
	gtk_notebook_set_show_tabs (book, count > 2);
	return TRUE;
#endif
}
/**
@brief focus output pane
@param from UNUSED the button, menu item etc which was activated
@param art action runtime data

@return TRUE if the tab was found and made current
*/
static gboolean _e2_output_focus_action (gpointer from, E2_ActionRuntime *art)
{
	gtk_widget_grab_focus (GTK_WIDGET (curr_tab->text));
	//action data, if any, is a string with tab number
	if (art->data == NULL || *(gchar *)art->data == '\0')
		return TRUE;
	else
	{
		gchar *end;
		gulong num = strtoul ((gchar *)art->data, &end, 10);
		if (*end != '\0')
			return FALSE;
		if (num == 0 || num > g_list_length (app.tabslist))
			return FALSE;
#ifdef USE_GTK2_10
		//there may be gaps in the tab labels
		//and for gtk >= 2.10, tabs can be in any order or in any notebook,
		//so check all tabs to find the matching label
		GList *member;
		for (member = app.tabslist; member != NULL; member = member->next)
		{
			E2_OutputTabRuntime *tab = (E2_OutputTabRuntime *)member->data;
			if (tab->book == app.outbook && tab->labelnum == num)
			{
				GtkWidget *book;
# if defined(E2_TABS_DETACH) && !defined(E2_VTE)
				if (tab->detached)	//tab has been dropped to a separate window
				{
					book = gtk_widget_get_ancestor (tab->scroll, GTK_TYPE_NOTEBOOK);
					gtk_widget_grab_focus (tab->dropwindow);
				}
				else
# endif
					book = tab->book;
				gint indx = gtk_notebook_page_num (GTK_NOTEBOOK (book), tab->scroll);
				gtk_notebook_set_current_page (GTK_NOTEBOOK (book), indx);
				if (tab != curr_tab)
				{
					//swap with mimimum race-risk ...
					*curr_tab = app.tab;	//backup current tab's data from stack to heap
					app.tab = *tab;	//get the replacement stuff into stackspace
					curr_tab = tab;
					app.outbook = tab->book;
					//adjust all relevant child foreground-tab pointers to/from the stacked tab data
					e2_command_retab_children (&app.tab, curr_tab);
					printd (DEBUG, "output tab change, new current-tab ID is %d", curr_tab->labelnum);
				}
				break;
			}
		}
		return (member != NULL);
#else
		gtk_notebook_set_current_page (GTK_NOTEBOOK (app.outbook), num -1);
		E2_OutputTabRuntime *tab = g_list_nth_data (app.tabslist, num - 1);
		if (tab != curr_tab)
		{
			//swap with mimimum race-risk ...
			*curr_tab = app.tab;	//backup current tab's data from stack to heap
			app.tab = *tab;	//get the replacement stuff into stackspace
			curr_tab = tab;
			app.outbook = tab->book;
			//adjust all relevant child foreground-tab pointers to/from the stacked tab data
			e2_command_retab_children (&app.tab, curr_tab);
			printd (DEBUG, "output tab change, new current-tab ID is %d", num - 1);
		}
		return TRUE;
#endif
	}
}
/**
@brief popup output pane menu
@param from the focused textview
@param art UNUSED action runtime data

@return TRUE always
*/
static gboolean _e2_output_menu_action (gpointer from, E2_ActionRuntime *art)
{
	/* Toolbar/menu actions need not originate from a textview. In particular,
	 * never use a VTE widget with the text-buffer editor or menu positioning. */
#ifdef E2_VTE
	if (!GTK_IS_TEXT_VIEW (from) && e2_terminal_show_menu ()) return TRUE;
#endif
	_e2_output_popup_menu_cb (GTK_WIDGET (app.tab.text), &app.tab);
	return TRUE;
}
/**
@brief activate filetype item if any at the pointer in output pane
This is primarily for a pointer-button action
@param from the button, menu item etc which was activated
@param art UNUSED action runtime data

@return TRUE if there was a recognised filetype string to open
*/
static gboolean _e2_output_open_filetype (gpointer from, E2_ActionRuntime *art)
{
	gint x, y;
#ifdef USE_GTK3_0
	if (!e2_utils_get_pointer_position (GTK_WIDGET (curr_tab->text), &x, &y))
		return FALSE;
#else //gtk 2
	if (gdk_window_get_pointer (
# ifdef USE_GTK2_14
			gtk_widget_get_window (GTK_WIDGET (curr_tab->text)),
# else
			GTK_WIDGET (curr_tab->text)->window,
# endif
			&x, &y, NULL) == NULL)
		return FALSE;
#endif

	gchar *text = _e2_output_get_item_at_pointer (x, y, curr_tab, TRUE);
	if (text != NULL)
	{
		gboolean retval = _e2_output_open_text (text, TRUE);
		g_free (text);
		return retval;
	}

	return FALSE;
}

  /******************/
 /***** public *****/
/******************/

/**
@brief get selected, or near-cursor, text
@param expand TRUE to try to match a file name/path around the cursor

@return an allocated string, or NULL
*/
gchar *e2_output_get_active_text (gboolean expand)
{
	GtkTextIter start, end;
	E2_OutputTabRuntime *rt = &app.tab;
	gtk_text_buffer_get_bounds (rt->buffer, &start, &end);
	if (gtk_text_iter_equal (&start, &end))
		return NULL;

	if (expand)
	{
		GdkRectangle rect;
		gint win_x, win_y;
#ifdef USE_GTK3_0
		gtk_text_view_get_cursor_locations (rt->text, NULL, &rect, NULL);
#else
		gtk_text_buffer_get_iter_at_mark (rt->buffer, &start,
			gtk_text_buffer_get_insert (rt->buffer));
		gtk_text_view_get_iter_location (rt->text, &start, &rect);
#endif
		gtk_text_view_buffer_to_window_coords (rt->text, GTK_TEXT_WINDOW_WIDGET,
			rect.x, rect.y, &win_x, &win_y);
		return _e2_output_get_item_at_pointer (win_x, win_y, rt, FALSE);
	}
	else if (gtk_text_buffer_get_selection_bounds (rt->buffer, &start, &end))
		return gtk_text_buffer_get_text (rt->buffer, &start, &end, FALSE);

	return NULL;
}

#ifdef E2_OUTPUTSTYLES
void e2_output_clear_styles (E2_OutputTabRuntime *rt, const gchar *origin)
{
	if (rt->styles != NULL)
		g_hash_table_remove (rt->styles, origin);
}
#endif
/**
@brief [re]register all key-binding callbacks for an output-tab textview
There are also generic keypress-event bindings with 'higher priority' than these
@param textview the widget being processed
@return
*/
void e2_output_register_keybindings (GtkWidget *textview)
{
	//other "key-press-event" connection(s) have non-NULL data
	//also, if needed, could use bindings cb func
	guint id = g_signal_lookup ("key-press-event", GTK_TYPE_TEXT_VIEW);
	g_signal_handlers_disconnect_matched (G_OBJECT (textview),
		G_SIGNAL_MATCH_ID | G_SIGNAL_MATCH_DATA , id, 0, NULL, NULL, NULL);
	gchar *category = g_strconcat(_C(17),".",_C(23),".",_C(28),NULL);  //_("general.main.output
	e2_keybinding_enrol (textview, category, (void(*)(E2_OptionSet*))NULL); //connection may be sync or async, see E2_IDLE_KEYSYNC
	g_free (category);
}
#ifdef E2_MOUSECUSTOM
/**
@brief [re]register all button-event callbacks for an output-tab textview
This should be applied before 'normal' button-event callbacks are connected
@param textview the widget being processed
@return
*/
void e2_output_register_pointerbindings (GtkWidget *textview)
{
	gchar *category = g_strconcat(_C(17),".",_C(23),".",_C(28),NULL);  //_("general.main.output
	//default bindings added centrally for core widgets, so NULL default-setter funcs here
	e2_mousebinding_enrol (textview, category, (void(*)(E2_OptionSet*))NULL);
# ifdef E2_PTRGESTURES
	e2_mousegesture_enrol (textview, category, (void(*)(E2_OptionSet*))NULL);
# endif
	g_free (category);
}
#endif
/**
@brief show end-of-output message in tab associated with @a tab

@param tab pointer to tab runtime
@param beep TRUE to sound when the message is printed

@return
*/
void e2_output_print_end (E2_OutputTabRuntime *tab, gboolean beep)
{
	e2_output_print (tab, _("-- end-of-output --"), NULL, TRUE, "small", "unimp", NULL);
	if (beep)
		e2_utils_beep ();
}
/**
@brief show error message @a msg in current output pane tab, with beep

@param msg message
@param freemsg TRUE to free @a msg after it has been shown

@return
*/
//FIXME use the "correct" tab instead of always the current one
void e2_output_print_error (gchar *msg, gboolean freemsg)
{
	e2_output_print (&app.tab, msg, NULL, TRUE, E2_ERRORTAGS, NULL);
	if (freemsg)
		g_free (msg);
	e2_utils_beep ();
}
/**
@brief show system error message in current output pane tab, with beep

@return
*/
//FIXME use the "correct" tab instead of always the current one
void e2_output_print_strerrno (void)
{
	e2_output_print (&app.tab, (gchar *) g_strerror (errno), NULL, TRUE,
		E2_ERRORTAGS, NULL);
	e2_utils_beep ();
}
/**
@brief show @a msg in output pane

@a msg is converted to UTF-8 if it's not that encoding already
Provides special handling of any '\\b', '\\r' char(s) in @a msg
If E2_OUTPUTSTYLES is defined, provides special handling of terminal escape-codes
to colorise desired parts of displayed text
For an error message, style parameters are ignored
Expects BGL to be on/closed

@param tab pointer to data structure for the tab to get the message
@param msg actual message
@param origin context to which the message belongs (eg a pid string) or NULL for default
@param newline TRUE if @a msg is to be printed with pre- and post- newline
@param first_tag one or more tags to apply, terminated by NULL

@return
*/
void e2_output_print (E2_OutputTabRuntime *tab, gchar *msg, gchar *origin,
	gboolean newline, const gchar *first_tag, ...)
{
	//early exit
	if (msg == NULL || *msg == '\0') return;

	//ensure that there's an origin set
	if (origin == NULL)
		origin = "default";	//no translate

	//Background messages use unread markers in the VTE tools layout.
#ifndef E2_VTE
	//show the output pane if the user wishes that
	if (!app.output.visible && e2_option_bool_get_direct (app.output.opt_show_on_new))
	{
		e2_window_output_show (NULL, NULL);
	}

#endif
	//the copy will be edited
	gchar *utf;
	if (g_utf8_validate (msg, -1, NULL))
		utf = g_strdup (msg);
	else
	{
		//convert to utf before inserting
		GError *error = NULL;
		utf = g_locale_to_utf8 (msg, -1, NULL, NULL, &error);
		if (error != NULL)
		{
			printd (WARN, "locale string to UTF8 conversion failed: %s", error->message);
			g_error_free (error);
			utf = e2_utf8_from_locale_fallback (msg);
		}
	}
#ifdef E2_OUTPUTSTYLES
	//prepend any carryover from previous message
	E2_OutputStyle *style = (tab->styles == NULL) ? NULL :
		g_hash_table_lookup (tab->styles, origin);
	if (style != NULL && style->carryover != NULL)
	{
		gchar *joined = g_strconcat (style->carryover, utf, NULL);
		g_free (utf);
		utf = joined;
		g_free (style->carryover);
		style->carryover = NULL;
	}
#endif

	GtkTextBuffer *buffer = tab->buffer;
	GtkTextIter start, end;
	GtkTextMark *msg_start_mark = NULL;	//set when a part of the message is in the buffer
	gboolean line_return = FALSE;
	gint back_prior = 0;	//no. of characters to delete from the previous text of this context
	//special characters are processed while the text is moved to the start of utf,
	//[utf, to) is the text which isn't in the buffer yet
	gchar *from = utf, *to = utf;
	gchar *strend = utf + strlen (utf);

#define FLUSH_TEXT \
	if (to > utf) \
	{ \
		_e2_output_insert_text (tab, origin, utf, to - utf, &start, &end, \
			newline && msg_start_mark == NULL, back_prior); \
		if (msg_start_mark == NULL) \
			msg_start_mark = gtk_text_buffer_create_mark (buffer, NULL, &start, TRUE); \
		back_prior = 0; \
		to = utf; \
	}

	while (from < strend)
	{
		gchar c = *from;
#ifdef E2_OUTPUTSTYLES
		if (c == 27)		//escape
		{
			gchar *next = _e2_output_skip_escape (from, strend);
			if (next == NULL)
			{
				//the rest is probably in the next message
				if (!newline)
					_e2_output_get_style (tab, origin)->carryover = g_strdup (from);
				break;
			}
			if (from[1] == '[' && next[-1] == 'm')
			{
				FLUSH_TEXT
				_e2_output_parse_style (from + 2, _e2_output_get_style (tab, origin));
			}
			//other sequences are just ignored
			from = next;
		}
		else
#endif
		if (c == '\r')		//carriage return
		{
			while (*++from == '\r');
			if (*from == '\n')	//line end
				*to++ = '\r';
			else if (from == strend)
				line_return = !newline;	//wait until next msg before doing anything
			else
			{
				gchar *line;
				for (line = to; line > utf && line[-1] != '\n'; line--);
				if (line > utf && *from != 27)
					to = line;	//following text replaces the line
				else
				{
					if (to == utf)	//just get the position
						_e2_output_insert_text (tab, origin, utf, 0, &start, &end,
							FALSE, back_prior);
					FLUSH_TEXT
					back_prior = 0;
					_e2_output_return_line (tab, origin, &end);
				}
			}
		}
		else if (c == '\b')	//backspace
		{
			from++;
			if (to == utf)
				back_prior++;	//delete from the previous text in this context
			else if (to[-1] != '\n')
				to = g_utf8_prev_char (to);
		}
		else
		{
			*to++ = c;
			from++;
		}
	}
#undef FLUSH_TEXT
	//process the remainder, maybe nothing
	_e2_output_insert_text (tab, origin, utf, to - utf, &start, &end,
		newline && msg_start_mark == NULL, back_prior);
	if (msg_start_mark != NULL) //some of msg inserted before
	{
		//get the overall start of inserted msg
		gtk_text_buffer_get_iter_at_mark (buffer, &start, msg_start_mark);
		gtk_text_buffer_delete_mark (buffer, msg_start_mark);
	}
	g_free (utf);

	if (first_tag != NULL)
	{
		//apply style-tags for added text
		GtkTextTagTable *table = gtk_text_buffer_get_tag_table (buffer);
		va_list args;
		va_start (args, first_tag);
		const gchar *tag_name = first_tag;
		while (tag_name != NULL)
		{
			GtkTextTag *tag = gtk_text_tag_table_lookup (table, tag_name);
			if (tag != NULL)
				gtk_text_buffer_apply_tag (buffer, tag, &start, &end);
			tag_name = va_arg (args, const gchar*);
		}
		va_end (args);
	}

	GtkTextMark *origin_mark = gtk_text_buffer_get_mark (buffer, origin);
	if (line_return)
		//the line will be replaced by the next message
		_e2_output_return_line (tab, origin, &end);
	else if (newline)
	{	//trailing \n
		gtk_text_buffer_insert (buffer, &end, "\n", 1);
		gtk_text_buffer_move_mark (buffer, origin_mark, &end);
	}

	//scroll down if necessary
	if (//scrolling to new output is in effect
		e2_option_bool_get_direct (app.output.opt_jump)
		&& (//manual scrolling has not moved the insert mark off-screen
			g_atomic_int_get (&tab->onscreen) == 1
			//OR scroll regardless of whether manually scrolled away
			|| !e2_option_bool_get_direct (app.output.opt_jump_follow))
		&& (
			//added text is at the end of the buffer
			gtk_text_iter_is_end (&end)
			//OR don't care whether added text is at the end of the buffer
			|| !e2_option_bool_get_direct (app.output.opt_jump_end)))
	{
		_e2_output_iter_check_visible (tab, &end);
		if (g_atomic_int_compare_and_exchange (&tab->onscreen, 0, 1))
			//the end of the added text is not visible now
			gtk_text_view_scroll_to_mark (tab->text, origin_mark, 0.0, TRUE, 0.1, 1.0);
	}
}
/**
@brief update several output pane textview settings to conform to current config parameters
Used only during window re-creation
@return
*/
void e2_output_update_style (void)
{
	const gchar *fntname = e2_utils_get_output_font ();
	PangoFontDescription *font_desc = pango_font_description_from_string (fntname);
	app.output.font_size = pango_font_description_get_size (font_desc);	//(pixels or points) * PANGO_SCALE
	GList *member;
	for (member = app.tabslist; member != NULL; member = member->next)
	{
		E2_OutputTabRuntime *tab = member->data;
		GtkTextView *tvw = tab->text;
		_e2_output_set_op_wrap_hook
			(GINT_TO_POINTER (e2_option_int_get ("output-wrap-mode")), tab);
		gtk_text_view_set_left_margin (tvw,
			e2_option_int_get ("output-left-margin"));
		gtk_text_view_set_right_margin (tvw,
			e2_option_int_get ("output-right-margin"));
		e2_widget_set_font (GTK_WIDGET (tvw), fntname);
		GtkTextBuffer *buf = ((E2_OutputTabRuntime *)member->data)->buffer;
		GtkTextTagTable *table = gtk_text_buffer_get_tag_table (buf);

		GtkTextTag *tag = gtk_text_tag_table_lookup (table, "cmand");
		g_object_set (G_OBJECT (tag), "foreground",
			e2_option_str_get ("color-command"), NULL);
		tag = gtk_text_tag_table_lookup (table, "posit");
		g_object_set (G_OBJECT (tag), "foreground",
			e2_option_str_get ("color-positive"), NULL);
		tag = gtk_text_tag_table_lookup (table, "negat");
		g_object_set (G_OBJECT (tag), "foreground",
			e2_option_str_get ("color-negative"), NULL);
		tag = gtk_text_tag_table_lookup (table, "unimp");
		g_object_set (G_OBJECT (tag), "foreground",
			e2_option_str_get ("color-unimportant"), NULL);
		tag = gtk_text_tag_table_lookup (table, "small");
		g_object_set (G_OBJECT (tag), "size",
			(gint) (PANGO_SCALE_SMALL * app.output.font_size), NULL);
	}
	pango_font_description_free (font_desc);
}
/**
@brief create output pane

Create initial output pane - with initial no. of panes as per cache

@return notebook, one or more pages, each containing an output pane
*/
GtkWidget *e2_output_create_notebook (gint count)
{
	//create notebook for tabs, no callback until all pages created
	GtkWidget *outputbook = gtk_notebook_new ();
	g_object_set_data (G_OBJECT (outputbook), "e2-output-book", outputbook);

	GtkNotebook *book = GTK_NOTEBOOK (outputbook);
	gtk_notebook_set_show_tabs (book, (count > 1));
	gtk_notebook_popup_enable (book);

	GtkCornerType where = (GtkCornerType) e2_option_sel_get ("scrollbar-position");
#ifdef ADJACENT_TABS
	if (where == GTK_CORNER_TOP_LEFT || where == GTK_CORNER_BOTTOM_LEFT)
		gtk_notebook_set_tab_pos (book, GTK_POS_RIGHT);
	else
		gtk_notebook_set_tab_pos (book, GTK_POS_LEFT);
#else
	if (where == GTK_CORNER_TOP_LEFT || where == GTK_CORNER_BOTTOM_LEFT)
		gtk_notebook_set_tab_pos (book, GTK_POS_LEFT);
	else
		gtk_notebook_set_tab_pos (book, GTK_POS_RIGHT);
#endif
	gtk_notebook_set_scrollable (book, TRUE);
	gtk_notebook_set_show_border (book, FALSE);
	const gchar *fntname = e2_utils_get_output_font ();
	PangoFontDescription *font_desc = pango_font_description_from_string
			(fntname);
	app.output.font_size = pango_font_description_get_size (font_desc);//(pixels or points) * PANGO_SCALE
	if (app.output.font_size == 0)	//in case of invalid font name string
	{
		//set 10-point default
		app.output.font_size =
			(pango_font_description_get_size_is_absolute (font_desc)) ?
			10 * PANGO_SCALE * 96 / 72 :	//assume screen is 96 DPI
			10 * PANGO_SCALE;
	}

	pango_font_description_free (font_desc);
	printd (DEBUG, "stacked tab is at %x", &app.tab);
	//we're always going to have at least 1 tab, which gets the initial focus
	gint i;
	E2_OutputTabRuntime *tab = NULL;	//assignment for complier-warning prevention only
	//iterate backward so that we end with the first (default) tab
	for (i = count ; i > 0 ; i--)
	{
		tab = ALLOCATE0 (E2_OutputTabRuntime);	//FIXME only deallocated by the user, not at session end
		CHECKALLOCATEDFATAL (tab);
//		printd (DEBUG, "created tab data at %x", tab);
		tab->book = outputbook;
		app.tabslist = g_list_prepend (app.tabslist, tab);
		GtkWidget *sw = _e2_output_create_view (tab);
		gchar *labltxt = g_strdup_printf ("%d", i);	//tab labels are numbers
		GtkWidget *label = gtk_label_new (labltxt);
		gtk_notebook_prepend_page (book, sw, label);
		g_free (labltxt);
#ifdef USE_GTK2_10
		tab->labelnum = i;	//labels are local to this pane's notebook
		gtk_notebook_set_tab_reorderable (book, sw, TRUE);
# if defined(E2_TABS_DETACH) && !defined(E2_VTE)
		gtk_notebook_set_tab_detachable (book, sw, TRUE);
# endif
#endif
	}
	//last-added one becomes current
	//its current-page is set when the window is shown
	app.tabcount += count;
	if (curr_tab == NULL)
	{
		app.tab = *tab;
		curr_tab = tab;
		app.outbook = outputbook;
	}

#if defined(E2_TABS_DETACH) && !defined(E2_VTE)
	//enable tab dragging to new windows
# ifdef USE_GTK2_12DND
#  ifdef USE_GTK3_0
	gchar bookname[16];
	snprintf (bookname, 16, "%x", GPOINTER_TO_UINT(outputbook));	//create instance-specific name
	gtk_notebook_set_group_name (book, bookname);
#  else
	gtk_notebook_set_group (book, outputbook);	//instance-specific pointer
#  endif
	g_signal_connect (G_OBJECT (outputbook), "create-window",
		G_CALLBACK (_e2_output_tab_drop_new), NULL);	//CHECKME user_data
# else
	//this is the gtk 2.10 approach
	gtk_notebook_set_group_id (book, getpid());
	gtk_notebook_set_window_creation_hook
		((GtkNotebookWindowCreationFunc) _e2_output_tab_drop_new,
		NULL, //CHECKME gpointer data
		NULL);	//(GDestroyNotify) destroy
# endif
	//enable processing of tabs being dragged back from a new window
	gtk_drag_dest_set (outputbook, GTK_DEST_DEFAULT_DROP, target_table2, n_targets2,
		GDK_ACTION_MOVE);
	g_signal_connect (G_OBJECT (outputbook), "drag-data-received",
		G_CALLBACK (_e2_output_tabdrag_data_received_cb), NULL);	//CHECKME user_data
	//capture clicks on tab labels
	g_signal_connect (G_OBJECT (outputbook), "grab-focus",
		G_CALLBACK (_e2_output_grab_focus_cb), NULL);
//	g_signal_connect (G_OBJECT (outputbook), "focus-in-event",
//		G_CALLBACK (_e2_output_focus_in_cb), NULL);
	//for unblocking
	g_signal_connect (G_OBJECT (outputbook), "page-removed",
		G_CALLBACK (_e2_output_tabgone_cb), app.main_window);
#endif
	g_signal_connect (G_OBJECT (outputbook), "switch-page",
		G_CALLBACK (_e2_output_tabchange_cb), NULL);	//no data

	return outputbook;
}

GtkWidget *e2_output_initialise (void)
{
	//setup data common to all tabs
	//all of these are needed for the context menu, whose list of options ends at a NULL
	app.output.opt_show_on_new = e2_option_get ("show-output-window-on-output");
	app.output.opt_show_on_focus_in = e2_option_get ("command-line-show-output-on-focus-in");
	app.output.opt_hide_on_focus_out = e2_option_get ("command-line-hide-output-on-focus-out");
	app.output.opt_jump = e2_option_get ("output-jump-new");
	app.output.opt_jump_follow = e2_option_get ("output-jump-new-following");
	app.output.opt_jump_end = e2_option_get ("output-jump-new-end");

	//setup mutex to protect threaded access to print-function static variables
#ifdef USE_GLIB2_32
	g_rec_mutex_init (&print_mutex); //maybe not needed for static data
#else
	g_static_rec_mutex_init (&print_mutex);
#endif
	gint count = MAX (app.tabcount, 1);
#ifdef E2_VTE
	/* The cached total includes the second pane's mandatory output page. */
	count = MAX (count - 1, 1);
#endif
	app.tabcount = 0;
	return e2_output_create_notebook (count);
}
/**
@brief register actions related to output pane

@return
*/
void e2_output_actions_register (void)
{
#ifdef E2_VTE
	e2_terminal_actions_register ();
#endif
	E2_Action actions[] =
	{
	{g_strconcat(_A(10),".",_A(30),NULL),_e2_output_open_filetype,FALSE,E2_ACTION_TYPE_ITEM,0,NULL,NULL},
	{g_strconcat(_A(10),".",_A(36),NULL),_e2_output_clear_action, FALSE,E2_ACTION_TYPE_ITEM,0,NULL,NULL},
	{g_strconcat(_A(10),".",_A(74),NULL),_e2_output_print_action, TRUE, E2_ACTION_TYPE_ITEM,0,NULL,NULL},
	{g_strconcat(_A(10),".",_A(57),NULL),_e2_output_help_action,  TRUE, E2_ACTION_TYPE_ITEM,0,NULL,NULL},
	{g_strconcat(_A(10),".",_A(80),NULL),_e2_output_scroll_step,  TRUE, E2_ACTION_TYPE_ITEM,0,GINT_TO_POINTER(TRUE),NULL},
	{g_strconcat(_A(10),".",_A(81),NULL),_e2_output_scroll_step,  TRUE, E2_ACTION_TYPE_ITEM,0,GINT_TO_POINTER(FALSE),NULL},
	{g_strconcat(_A(10),".",_A(71),NULL),_e2_output_scroll_page,  TRUE, E2_ACTION_TYPE_ITEM,0,GINT_TO_POINTER(TRUE),NULL},
	{g_strconcat(_A(10),".",_A(72),NULL),_e2_output_scroll_page,  TRUE, E2_ACTION_TYPE_ITEM,0,GINT_TO_POINTER(FALSE),NULL},
	{g_strconcat(_A(10),".",_A(55),NULL),_e2_output_scroll_all,   TRUE, E2_ACTION_TYPE_ITEM,0,GINT_TO_POINTER(TRUE),NULL},
	{g_strconcat(_A(10),".",_A(56),NULL),_e2_output_scroll_all,   TRUE, E2_ACTION_TYPE_ITEM,0,GINT_TO_POINTER(FALSE),NULL},
	{g_strconcat(_A(10),".",_A(31),NULL),_e2_output_tab_add,      FALSE,E2_ACTION_TYPE_ITEM,0,NULL,NULL},
	{g_strconcat(_A(10),".",_A(45),NULL),_e2_output_tab_remove,   FALSE,E2_ACTION_TYPE_ITEM,0,NULL,NULL},	//FIXME data
	{g_strconcat(_A(10),".",_A(50),NULL),_e2_output_focus_action, TRUE, E2_ACTION_TYPE_ITEM,0,NULL,NULL},	//optional arg is string tab number
	{g_strconcat(_A(10),".",_A(88),NULL),_e2_output_menu_action,  TRUE, E2_ACTION_TYPE_ITEM,0,NULL,NULL},
	};
	guint i, count = sizeof (actions)/sizeof (E2_Action);
	for (i = 0; i < count; i++)
		e2_action_register (&actions[i]);
}
/**
@brief register options related to output pane

@return
*/
void e2_output_options_register (void)
{
#ifdef E2_VTE
	e2_terminal_options_register ();
#endif
	gchar *group_name = g_strconcat(_C(6),".",_C(28),":",_C(26),NULL); //_("commands.output:miscellaneous"
	e2_option_bool_register ("show-output-window-on-output", group_name,
		_("show output pane when a new message appears"),
		_("This will ensure you don't miss any messages"), NULL, FALSE,
#ifdef E2_VTE
        E2_OPTION_FLAG_HIDDEN | E2_OPTION_FLAG_FREEGROUP);
#else
        E2_OPTION_FLAG_ADVANCED | E2_OPTION_FLAG_FREEGROUP);
#endif
    e2_option_bool_register ("command-line-show-output-on-focus-in", group_name,
		_("show output pane if the command line is focused"),
		_("This causes the output pane to be opened when you are about enter a command"),
		NULL, FALSE,
		E2_OPTION_FLAG_ADVANCED); //? | E2_OPTION_FLAG_BUILDBARS);
	e2_option_bool_register ("command-line-hide-output-on-focus-out", group_name,
		_("hide output pane if the command line is unfocused"),
		_("This causes the output pane to be closed when you move focus away from the command line"),
		NULL, FALSE,
		E2_OPTION_FLAG_ADVANCED); //? | E2_OPTION_FLAG_BUILDBARS);
	e2_option_bool_register ("fileop-show", group_name, _("show commands"),
 		_("This echoes the commands that are run and their exit value"), NULL, TRUE,
		E2_OPTION_FLAG_ADVANCED);
	e2_option_bool_register ("output-jump-new", group_name, _("scroll to new output"),
		_("This will automatically scroll the output pane content, to show new message(s)"), NULL, TRUE,
		E2_OPTION_FLAG_ADVANCED);
	e2_option_bool_register ("output-jump-new-following", group_name, _("only scroll when really following"),
		_("This stops automatic pane scrolling to new output if you've manually scrolled away"),
		"output-jump-new", TRUE,
		E2_OPTION_FLAG_ADVANCED);
	e2_option_bool_register ("output-jump-new-end", group_name, _("only scroll when new output is at the end"),
		_("This stops pane scrolling if a different process has displayed text after the current insert position"),
  		"output-jump-new", FALSE,
		E2_OPTION_FLAG_ADVANCED);
	e2_option_str_register ("output-select-separators", group_name, _("auto-selection boundary characters"),
		_("Character(s), usually punctuation, any of which will set a boundary for auto-selected text"),
		NULL, "", E2_OPTION_FLAG_ADVANCED);
	const gchar *opt_wrap_mode[] = {_("none"), _("everywhere"), _("words"), NULL};
	group_name = g_strconcat(_C(6),".",_C(28),":",_C(39),NULL);	//_("commands.output:style"
	e2_option_sel_register ("output-wrap-mode", group_name, _("line wrap mode"),
		_("If mode is 'none', a horizontal scrollbar will be available. Mode 'words' wraps between words, splitting words only when they are wider than the pane"),
		NULL, 2, opt_wrap_mode,
		E2_OPTION_FLAG_ADVANCED | E2_OPTION_FLAG_FREEGROUP | E2_OPTION_FLAG_BUILDALL);
	e2_option_int_register ("output-left-margin", group_name, _("left margin (pixels)"),
		_("This is the left margin between the output-pane edge and the text in it"),
		NULL, 6, 0, 1000,
		E2_OPTION_FLAG_ADVANCED);
	e2_option_int_register ("output-right-margin", group_name, _("right margin (pixels)"),
		_("This is the right margin between the output-pane edge and the text in it"),
		 NULL, 2, 0, 1000,
		E2_OPTION_FLAG_ADVANCED);
	e2_option_bool_register ("custom-output-font",
		group_name, _("use custom font"),
		_("If activated, the font specified below will be used, instead of the theme default"),
		NULL, FALSE,
		E2_OPTION_FLAG_BASIC | E2_OPTION_FLAG_BUILDOUT);
	e2_option_font_register ("output-font", group_name, _("custom output font"),
		_("This is the font used for text in the output pane"), "custom-output-font", "Sans 10", 	//_I( font name
		E2_OPTION_FLAG_BASIC | E2_OPTION_FLAG_BUILDOUT);
//	group_name = g_strconcat(_C(33),".",_C(2),":",_C(28),NULL); //_("panes.other colors:output"
	group_name = g_strconcat(_C(6),".",_C(28),":",_C(2),NULL);	//_("commands.output:colors"
	//CHECKME which of these output colors really do need the whole window to be reconstructed ?
	e2_option_color_register ("color-positive", group_name, _("positive color"),
		_("This color is used for messages about successful operations or other 'positive events'"),
		NULL, "dark green",
		E2_OPTION_FLAG_ADVANCED | E2_OPTION_FLAG_FREEGROUP | E2_OPTION_FLAG_BUILDOUT);
	e2_option_color_register ("color-negative", group_name, _("negative color"),
		_("This color is used for errors, warnings and other messages that should grab attention"),
		NULL, "red",
		E2_OPTION_FLAG_ADVANCED | E2_OPTION_FLAG_BUILDOUT);
	e2_option_color_register ("color-command", group_name, _("commands color"),
		_("This color is used for echoing issued commands"),
		NULL, "blue",
		E2_OPTION_FLAG_ADVANCED | E2_OPTION_FLAG_BUILDOUT);
	e2_option_color_register ("color-unimportant", group_name, _("unimportant color"),
		_("This color is used for messages of minor importance or other miscellaneous events"),
		NULL, "light grey",
		E2_OPTION_FLAG_ADVANCED | E2_OPTION_FLAG_BUILDOUT);
}
