/* $Id: e2_print.c 2815 2013-10-13 07:00:55Z tpgww $

Copyright (C) 2010-2017 tooar <tooar@emelfm2.net>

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

#ifdef USE_GTK2_10
#include "e2_print.h"
#include <string.h>

//#define SIMPLEPRINT
#ifdef SIMPLEPRINT

/**
@brief callback for "begin-print" signal on print-operation for selected or all text

@param op the print operation
@param context print context for the operation
@param rt runtime data struct for the dialog

@return
*/
static void _e2_view_dialog_begin_print_cb (GtkPrintOperation *op,
		GtkPrintContext *context, E2_ViewDialogRuntime *rt)
{
	GtkTextIter start, end;
	NEEDCLOSEBGL
	if (gtk_text_buffer_get_has_selection (rt->textbuffer))
		gtk_text_buffer_get_selection_bounds (rt->textbuffer, &start, &end);
	else
		gtk_text_buffer_get_bounds (rt->textbuffer, &start, &end);

	gchar *seltext = gtk_text_buffer_get_text (rt->textbuffer, &start, &end, FALSE);
	NEEDOPENBGL
	g_strstrip (seltext);
	if (*seltext != '\0')
	{
		PangoLayout *layout = gtk_print_context_create_pango_layout (context);
		//remember it for other uses
		g_object_set_data_full (G_OBJECT (context), "e2-print-layout", layout,
			(GDestroyNotify) g_object_unref);	//cleanup when context is destroyed
#ifdef USE_GTK3_0
		GtkStyleContext *sc = gtk_widget_get_style_context (rt->textview);
		PangoFontDescription *font_desc = gtk_style_context_get_font (sc,
			GTK_STATE_NORMAL);
#else
		PangoFontDescription *font_desc = gtk_widget_get_style (rt->textview)->font_desc;
#endif
		pango_layout_set_font_description (layout, font_desc);
		gdouble page_width = gtk_print_context_get_width (context); //in pixels
		//don't assume printer device-unit is one point
		gdouble dpi = gtk_print_context_get_dpi_x (context);
		page_width = page_width * 72 / dpi; //now in points
		pango_layout_set_width (layout, (gint) page_width * PANGO_SCALE);
		pango_layout_set_text (layout, seltext, -1);

		gdouble page_height = gtk_print_context_get_height (context); //in pixels
		if (!pango_font_description_get_size_is_absolute (font_desc))
		{
			dpi = gtk_print_context_get_dpi_y (context);
			page_height = page_height * 72 / dpi; //now in points
		}
		gint text_height = pango_font_description_get_size (font_desc) / PANGO_SCALE; //in points or pixels
		gint lines_per_page = page_height / text_height;
		gint line_count = pango_layout_get_line_count (layout);
		gint page_count = (line_count - 1) / lines_per_page + 1;	//round upwards
		gtk_print_operation_set_n_pages (op, page_count);

		//setup page header with filename
		PangoLayout *layout_name = gtk_print_context_create_pango_layout (context);
		g_object_set_data_full (G_OBJECT (context), "e2-print-name", layout_name,
			(GDestroyNotify) g_object_unref);	//cleanup when context is destroyed
		pango_layout_set_font_description (layout_name, font_desc);
		pango_layout_set_width (layout_name, (gint) page_width * PANGO_SCALE);
		gchar *base = g_path_get_basename (rt->localpath);
		gchar *page_title = F_FILENAME_FROM_LOCALE (base);
		pango_layout_set_text (layout_name, page_title, -1);
		g_free (base);
		F_FREE (page_title, base);
		//and for page counter, if > 1 page
		if (page_count > 1)
		{
			PangoLayout *layout_num = gtk_print_context_create_pango_layout (context);
			pango_layout_set_font_description (layout_num, font_desc);
//			pango_layout_set_alignment (layout_right, PANGO_ALIGN_RIGHT);
			g_object_set_data_full (G_OBJECT (context), "e2-print-page", layout_num,
				(GDestroyNotify) g_object_unref);	//cleanup when context is destroyed
		}
	}
	g_free (seltext);
}
/* *
@brief callback for "end-print" signal on print-operation for selected or all text

@param op UNUSED the print operation
@param context print context for the operation
@param data UNUSED data specified when callback was connected

@return
*/
/*static void _e2_view_dialog_end_print_cb (GtkPrintOperation *op,
	GtkPrintContext *context, gpointer data)
{
	NEEDCLOSEBGL
	NEEDOPENBGL
} */
/**
@brief callback for "draw-page" signal on print-operation for selected or all text

@param op UNUSED the print operation
@param context print context for the operation
@param page_num 0-based index of printed pages count
@param rt runtime data struct for the dialog

@return
*/
static void _e2_view_dialog_draw_page_cb (GtkPrintOperation *op,
	GtkPrintContext *context, gint page_num, E2_ViewDialogRuntime *rt)
{
//	NEEDCLOSEBGL
	cairo_t *cr = gtk_print_context_get_cairo_context (context);
	if (cr != NULL)
	{
//		PangoLayoutLine *line, *layout_lh, *layout_rh;
		gdouble dpi;
		//print header, comprising filename, and page-number if > 1 page
#ifdef USE_GTK3_0
		GtkStyleContext *sc = gtk_widget_get_style_context (rt->textview);
		PangoFontDescription *font_desc = gtk_style_context_get_font (sc,
			GTK_STATE_NORMAL);
#else
		PangoFontDescription *font_desc = gtk_widget_get_style (rt->textview)->font_desc;
#endif
		//CHECKME dpi_v instead of 72 ?
		cairo_move_to (cr, 0.0, - 10 * 72 / 25.4);	//left margin, up 10 mm from top of text
		PangoLayout *layout = g_object_get_data (G_OBJECT (context), "e2-print-name");
		pango_cairo_show_layout (cr, layout);

		gint n_pages;
		g_object_get (G_OBJECT (op), "n-pages", &n_pages, NULL);
		if (n_pages > 1)
		{
			PangoLayout *layout_right = g_object_get_data (G_OBJECT (context),
				"e2-print-page");
			gchar *page_text = g_strdup_printf ("%d / %d", page_num + 1, n_pages);
			pango_layout_set_text (layout_right, page_text, -1);
			g_free (page_text);
			gdouble page_width = gtk_print_context_get_width (context); //in pixels
			dpi = gtk_print_context_get_dpi_x (context);
			page_width = page_width * 72 / dpi; //in points
			gint layout_width;
			pango_layout_get_size (layout_right, &layout_width, NULL);
			//CHECKME dpi_v instead of 72 ?
			cairo_move_to (cr,
				page_width - layout_width / PANGO_SCALE, - 10 * 72 / 25.4); //up 10 mm from top of text
			pango_cairo_show_layout (cr, layout_right);
		}

		layout = g_object_get_data (G_OBJECT (context), "e2-print-layout");
		gdouble page_height = gtk_print_context_get_height (context);	//in pixels
		if (!pango_font_description_get_size_is_absolute (font_desc))
		{
			dpi = gtk_print_context_get_dpi_y (context);
			page_height = page_height / dpi * 72; //now in points
		}
		gint text_height = pango_font_description_get_size (font_desc) / PANGO_SCALE; //in pixels or points
		guint lines_per_page = page_height / text_height;
		gint line_count = pango_layout_get_line_count (layout);
		guint last_line = (line_count > lines_per_page * (page_num + 1)) ?
			lines_per_page * (page_num + 1) : line_count;
		guint pageline, fileline;
		for (pageline = 1, fileline = lines_per_page * page_num;	//CHECKME pageline=0 (move to tops of lines?)
				fileline < last_line; pageline++, fileline++)
		{
			PangoLayoutLine *linelay = pango_layout_get_line (layout, fileline);
			cairo_move_to (cr, 0, pageline * text_height);
			pango_cairo_show_layout_line (cr, linelay);
		}
	}
//	NEEDOPENBGL
}
/**
@brief callback for "status-changed" signal on print-operation for selected or all text

@param op the print operation
@param data UNUSED data specified when callback was connected

@return
*/
static void _e2_view_dialog_print_status_cb (GtkPrintOperation *op,
	gpointer data)
{
	NEEDCLOSEBGL
	GtkPrintStatus pstat = gtk_print_operation_get_status (op);
	NEEDOPENBGL
	switch (pstat)
	{
		case GTK_PRINT_STATUS_PENDING_ISSUE:
		case GTK_PRINT_STATUS_FINISHED:	//also for end of preview
		case GTK_PRINT_STATUS_FINISHED_ABORTED: //BAD for sync, maybe OK for async
			g_object_unref (G_OBJECT (op));	//cleanup, ref => 2
		default:
			break;
	}
}
/**
@brief asynchronously print currently-selected text or all text if no selection

@param menuitem UNUSED the activated widget in a dialog context-menu, or NULL
@param rt runtime struct to work on

@return
*/
void e2_dialog_print_cb (GtkMenuItem *menuitem, E2_ViewDialogRuntime *rt)
{
/*#ifdef USE_GTK2_18
	static GtkPrintSettings *settings = NULL;
#endif */
	static GtkPageSetup *page_setup = NULL;

	NEEDCLOSEBGL
	GtkPrintOperation *op = gtk_print_operation_new ();
/*#ifdef USE_GTK2_18
	if (settings == NULL)
		settings = gtk_print_settings_new ();
	gtk_print_operation_set_print_settings (op, settings);
#endif */
	if (page_setup == NULL)
	{
		page_setup = gtk_page_setup_new ();	//never cleaned
		gtk_page_setup_set_top_margin (page_setup, 25.0, GTK_UNIT_MM);
		gtk_page_setup_set_bottom_margin (page_setup, 20.0, GTK_UNIT_MM);
		gtk_page_setup_set_left_margin (page_setup, 20.0, GTK_UNIT_MM);
		gtk_page_setup_set_right_margin (page_setup, 20.0, GTK_UNIT_MM);
	}

	gtk_print_operation_set_default_page_setup (op, page_setup);
//	gtk_print_operation_set_current_page (op, 0); //enable current-page selection
#ifdef USE_GTK2_18
	gtk_print_operation_set_support_selection (op, TRUE);
	gtk_print_operation_set_has_selection (op, TRUE); //widget always enabled
	if (gtk_text_buffer_get_has_selection (rt->textbuffer))
	{
		GtkPrintSettings *settings = gtk_print_operation_get_print_settings (op);
		gtk_print_settings_set_print_pages (settings, GTK_PRINT_PAGES_SELECTION);
	}
	gtk_print_operation_set_embed_page_setup (op, TRUE);
#endif
//	gtk_print_operation_set_unit (op, GtkUnit unit); default is GTK_UNIT_PIXEL
	gtk_print_operation_set_allow_async (op, TRUE);

	g_signal_connect (G_OBJECT (op), "begin-print",
		G_CALLBACK (_e2_view_dialog_begin_print_cb), rt);
//	g_signal_connect (G_OBJECT (op), "end-print",
//		G_CALLBACK(_e2_view_dialog_end_print_cb), NULL);
	g_signal_connect (G_OBJECT (op), "draw-page",
		G_CALLBACK (_e2_view_dialog_draw_page_cb), rt);
	g_signal_connect (op, "status-changed",
		G_CALLBACK (_e2_view_dialog_print_status_cb), NULL);
	GError *error = NULL;
	GtkPrintOperationResult result = gtk_print_operation_run (op,
		GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG, GTK_WINDOW (rt->dialog), &error);

	switch (result)
	{
//		GObject *debug2;
		case GTK_PRINT_OPERATION_RESULT_ERROR:
			e2_output_print_error (error->message, FALSE);
			g_error_free (error);
/*		case GTK_PRINT_OPERATION_RESULT_APPLY:	//e.g. after sync preview
		case GTK_PRINT_OPERATION_RESULT_IN_PROGRESS:
	TOO HARD TO PROPERLY MANAGE SETTINGS REFCOUNT IN ALL USAGE CASES
*/
		default:
//			if (result != GTK_PRINT_OPERATION_RESULT_APPLY)//this for after sync preview
//				debug2 = G_OBJECT (op);	//refcount 2 in async mode
			if (!(result == GTK_PRINT_OPERATION_RESULT_IN_PROGRESS
				|| result == GTK_PRINT_OPERATION_RESULT_APPLY))	//e.g. after a sync preview cancelled
				g_object_unref (G_OBJECT (op));
			break;
	}
	NEEDOPENBGL
}
#endif //def SIMPLEPRINT

#ifndef SIMPLEPRINT
/* multiple of raw line-height to use for 'double' spacing */
#define SPACING_FACTOR 1.5
/* distance of the page-header above the text */
#define HEADER_POINTS (10 * 72 / 25.4)
/* paragraphs to be processed for each "paginate" signal */
#define PAGINATE_CHUNK 500

typedef struct _PrintData
{
	/* printed-file details. These are copies, as the dialog may be closed, or its
	   content changed, before the job is finished */
	gchar *text;		/* all of the text */
	gsize start;		/* bytes-offset in text of start of selection, or of the cursor */
	gsize end;			/* bytes-offset in text of end of selection, or same as start */
	gchar *title;		/* UTF-8 path or name, for page-header */
	PangoFontDescription *font_desc;
	gdouble fore[3];	/* inverted colours of the text, red, green, blue 0..1 */
	gdouble back[3];

	/* the part of the text which is to be printed */
	const gchar *from;
	const gchar *to;
	/* for determination of pages */
	const gchar *next;	/* start of the next paragraph to process */
	gdouble top;		/* points-offset of that from the top of the page */
	GArray *pages;		/* a pointer into text, for start of each page */

	gdouble page_height;/* points-height of each page of printed text (between top and bottom margins) */
	gdouble page_width;	/* ditto for width */
	gdouble extra_height; /* points-height added to each paragraph, if doublespace is TRUE */
	/* cached layouts */
	PangoLayout *lo_name; /* for file-path, in page-header if any */
	PangoLayout *lo_pagenum; /* for page-number, in header if any */
	PangoLayout *lo_line; /* for lines of text */
	/* widgets used in (and mainly owned by) preferences-tab in print-dialog */
	GtkWidget *invertbtn;
	GtkWidget *headerbtn;
	GtkWidget *wrapbtn;
	GtkWidget *doublebtn;
	GtkWidget *tabspin;
} PrintData;

/* session-parameters */
static gboolean printheader = TRUE;	/* put header on each page */
static gboolean printinvert = FALSE;/* invert colours */
static gboolean wraplines = TRUE;	//CHECKME reconcile with option "dialog-view-wrap"
static gboolean doublespace = FALSE;/* TRUE to expand the space between lines */
static gint tabsize = 8;
static GtkPrintSettings *print_settings = NULL;
static GtkPageSetup *page_setup = NULL;

/**
@brief cleanup allocated contents of @a pd, and the struct itself

@param pd data struct for the print job

@return
*/
static void _e2_print_data_free (PrintData *pd)
{
	g_free (pd->text);
	g_free (pd->title);
	if (pd->font_desc) pango_font_description_free (pd->font_desc);
	if (pd->pages) g_array_free (pd->pages, TRUE);
	if (pd->lo_name) g_object_unref (G_OBJECT (pd->lo_name));
	if (pd->lo_pagenum) g_object_unref (G_OBJECT (pd->lo_pagenum));
	if (pd->lo_line) g_object_unref (G_OBJECT (pd->lo_line));
	g_slice_free1 (sizeof (PrintData), pd);
}
/**
@brief invert @a color
@param color array with red, green, blue 0..1, to be inverted
@return
*/
static void _e2_print_color_invert (gdouble *color)
{
	gint i;
	gdouble mean = (color[0] + color[1] + color[2]) / 3;
	for (i = 0; i < 3; i++)
	{
		if (mean < 0.00005)
			color[i] = 1.0;
		else
			color[i] = MIN (1.0, color[i] * (1.0 - mean) / mean);
	}
}
/**
@brief get font and colours of the text in @a textview

@param textview the widget
@param pd data struct for the print job

@return
*/
static void _e2_print_get_style (GtkWidget *textview, PrintData *pd)
{
#ifdef USE_GTK3_0
	GtkStyleContext *sc = gtk_widget_get_style_context (textview);
# ifdef USE_GTK3_8
	gtk_style_context_get (sc, GTK_STATE_FLAG_NORMAL,
		GTK_STYLE_PROPERTY_FONT, &pd->font_desc, NULL);
# else
	pd->font_desc = pango_font_description_copy (
		gtk_style_context_get_font (sc, GTK_STATE_FLAG_NORMAL));
# endif
	GdkRGBA *fore, *back;
	gtk_style_context_get (sc, GTK_STATE_FLAG_NORMAL,
		GTK_STYLE_PROPERTY_COLOR, &fore,
		GTK_STYLE_PROPERTY_BACKGROUND_COLOR, &back,
		NULL);
	pd->fore[0] = fore->red;
	pd->fore[1] = fore->green;
	pd->fore[2] = fore->blue;
	if (back->alpha > 0.5)
	{
		pd->back[0] = back->red;
		pd->back[1] = back->green;
		pd->back[2] = back->blue;
	}
	else	//the colour belongs to some other part of the widget, ensure some contrast
		pd->back[0] = pd->back[1] = pd->back[2] =
			(pd->fore[0] + pd->fore[1] + pd->fore[2] > 1.5) ? 0.0 : 1.0;
	gdk_rgba_free (fore);
	gdk_rgba_free (back);
#else
	GtkStyle *style = gtk_widget_get_style (textview);
	pd->font_desc = pango_font_description_copy (style->font_desc);
	GdkColor c = style->text[GTK_STATE_NORMAL];
	pd->fore[0] = c.red / 65535.0;
	pd->fore[1] = c.green / 65535.0;
	pd->fore[2] = c.blue / 65535.0;
	c = style->base[GTK_STATE_NORMAL];
	pd->back[0] = c.red / 65535.0;
	pd->back[1] = c.green / 65535.0;
	pd->back[2] = c.blue / 65535.0;
#endif
	_e2_print_color_invert (pd->fore);
	_e2_print_color_invert (pd->back);
}
/**
@brief set text of the layout for the next paragraph

@param pd data struct for the print job
@param start start of the paragraph, or of the remainder of a wrapped one
@param limit where to stop, if the paragraph doesn't end before that

@return the start of the following paragraph, may be > @a limit
*/
static const gchar *_e2_print_set_paragraph (PrintData *pd, const gchar *start,
	const gchar *limit)
{
	const gchar *end = memchr (start, '\n', limit - start);
	const gchar *next = (end == NULL) ? limit + 1 : end + 1;
	if (end == NULL)
		end = limit;
	else if (end > start && *(end - 1) == '\r')
		end--;
	pango_layout_set_text (pd->lo_line, start, end - start);
	return next;
}
/**
@brief "create-custom-widget" signal callback on @a po

@param po the print operation data
@param pd data struct for the print job

@return
*/
static GObject *_e2_print_get_custom_tab_cb (GtkPrintOperation *po, PrintData *pd)
{
	NEEDCLOSEBGL
#ifdef USE_GTK3_0
	GtkWidget *vbox = gtk_box_new (GTK_ORIENTATION_VERTICAL, E2_PADDING);
#else
	GtkWidget *vbox = gtk_vbox_new (FALSE, E2_PADDING);
#endif

	GtkWidget *btn = gtk_check_button_new_with_mnemonic (_("Add page _header"));
	gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (btn), printheader);
	gtk_box_pack_start (GTK_BOX (vbox), btn, FALSE, FALSE, 0);
	pd->headerbtn = btn;

	btn = gtk_check_button_new_with_mnemonic (_("_Wrap text"));
	gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (btn), wraplines);
	gtk_box_pack_start (GTK_BOX (vbox), btn, FALSE, FALSE, 0);
	pd->wrapbtn = btn;

	btn = gtk_check_button_new_with_mnemonic (_("_Double-space lines"));
	gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (btn), doublespace);
	gtk_box_pack_start (GTK_BOX (vbox), btn, FALSE, FALSE, 0);
	pd->doublebtn = btn;

	btn = gtk_check_button_new_with_mnemonic (_("_Invert colours"));
	gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (btn), printinvert);
	gtk_box_pack_start (GTK_BOX (vbox), btn, FALSE, FALSE, 0);
	pd->invertbtn = btn;

#ifdef USE_GTK3_0
	GtkWidget *hbox = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, E2_PADDING_SMALL);
#else
	GtkWidget *hbox = gtk_hbox_new (FALSE, E2_PADDING_SMALL);
#endif
	GtkWidget *lbl = gtk_label_new (_("Tab size"));
	gtk_box_pack_start (GTK_BOX (hbox), lbl, FALSE, FALSE, 0);
	GtkWidget *spin = gtk_spin_button_new_with_range (1.0, 20.0, 1.0);
	gtk_spin_button_set_increments (GTK_SPIN_BUTTON (spin), 1.0, 4.0);
	gtk_spin_button_set_numeric (GTK_SPIN_BUTTON (spin), TRUE);
	gtk_spin_button_set_value (GTK_SPIN_BUTTON (spin), (gdouble) tabsize);
	gtk_box_pack_start (GTK_BOX (hbox), spin, FALSE, FALSE, 0);
	pd->tabspin = spin;
	lbl = gtk_label_new (_("spaces"));
	gtk_box_pack_start (GTK_BOX (hbox), lbl, FALSE, FALSE, 0);

	gtk_box_pack_start (GTK_BOX (vbox), hbox, FALSE, FALSE, 0);

#ifdef USE_GTK3_0
	hbox = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
#else
	hbox = gtk_hbox_new (FALSE, 0);
#endif
	gtk_box_pack_start (GTK_BOX (hbox), vbox, FALSE, FALSE, E2_PADDING);
	gtk_widget_show_all (hbox);

	NEEDOPENBGL
	return G_OBJECT (hbox);
}
/**
@brief "custom-widget-apply" signal callback on @a po

@param po the print operation data
@param tabchild UNUSED the page-widget for the print dialog's custom tab
@param pd data struct for the print job

@return
*/
static void _e2_print_apply_extras_cb (GtkPrintOperation *po,
	GtkWidget *tabchild, PrintData *pd)
{
//	NEEDCLOSEBGL
	printinvert = gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (pd->invertbtn));
	printheader = gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (pd->headerbtn));
	wraplines = gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (pd->wrapbtn));
	doublespace = gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (pd->doublebtn));
	tabsize = gtk_spin_button_get_value_as_int (GTK_SPIN_BUTTON (pd->tabspin));
//	NEEDOPENBGL
}
/**
@brief callback for "begin-print" signal on @a po
Setup printing generally. The pages are determined later

@param po the print operation data
@param context print context for the job
@param pd data struct for the print job

@return
*/
static void _e2_print_begin_cb (GtkPrintOperation *po, GtkPrintContext *context,
	PrintData *pd)
{
	pd->from = pd->text;
	pd->to = pd->text + strlen (pd->text);
	GtkPrintSettings *current_settings = gtk_print_operation_get_print_settings (po);
	if (current_settings != NULL && pd->start != pd->end
		&& gtk_print_settings_get_print_pages (current_settings) == GTK_PRINT_PAGES_SELECTION)
	{
		pd->from = pd->text + pd->start;
		pd->to = pd->text + pd->end;
	}
	//the end of the last line isn't the start of another one
	if (pd->to > pd->from && *(pd->to - 1) == '\n')
		pd->to--;

	NEEDCLOSEBGL
	PangoAttrList *attrs = pango_attr_list_new ();
	pango_attr_list_insert (attrs, pango_attr_font_desc_new (pd->font_desc));
	if (printinvert)
	{
		pango_attr_list_insert (attrs, pango_attr_foreground_new (
			(guint16)(65535 * pd->fore[0]), (guint16)(65535 * pd->fore[1]),
			(guint16)(65535 * pd->fore[2])));
		pango_attr_list_insert (attrs, pango_attr_background_new (
			(guint16)(65535 * pd->back[0]), (guint16)(65535 * pd->back[1]),
			(guint16)(65535 * pd->back[2])));
	}

	pd->page_height = gtk_print_context_get_height (context); //in points
	pd->page_width = gtk_print_context_get_width (context); //in points

	/* layout for each line of printed text */
	pd->lo_line = gtk_print_context_create_pango_layout (context);
	pango_layout_set_attributes (pd->lo_line, attrs);
	pango_layout_set_auto_dir (pd->lo_line, FALSE);
	pango_layout_set_width (pd->lo_line, pd->page_width * PANGO_SCALE);
	if (wraplines)
		pango_layout_set_wrap (pd->lo_line, PANGO_WRAP_WORD_CHAR); //default is WORD
	else
		pango_layout_set_ellipsize (pd->lo_line, PANGO_ELLIPSIZE_END);

	gint space_width, space_height, i;
	pango_layout_set_text (pd->lo_line, " ", 1);
	pango_layout_get_size (pd->lo_line, &space_width, &space_height);
	pd->extra_height = (doublespace) ?
		(gdouble) space_height / PANGO_SCALE * (SPACING_FACTOR - 1) : 0.0;

	/* populate tab positions for tabsize spaces per tab, any others have the same distance */
	gint tabcount = 80 / tabsize;
	PangoTabArray *tabs = pango_tab_array_new (tabcount, FALSE);
	for (i = 0; i < tabcount; i++)
		pango_tab_array_set_tab (tabs, i, PANGO_TAB_LEFT, tabsize * space_width * (i + 1));
	pango_layout_set_tabs (pd->lo_line, tabs);
	pango_tab_array_free (tabs);

	if (printheader)
	{
		pd->lo_name = gtk_print_context_create_pango_layout (context);
		pango_layout_set_attributes (pd->lo_name, attrs);
		pango_layout_set_auto_dir (pd->lo_name, FALSE);
		pango_layout_set_ellipsize (pd->lo_name, PANGO_ELLIPSIZE_START);
		pango_layout_set_text (pd->lo_name, pd->title, -1);

		pd->lo_pagenum = gtk_print_context_create_pango_layout (context);
		pango_layout_set_attributes (pd->lo_pagenum, attrs);
		pango_layout_set_auto_dir (pd->lo_pagenum, FALSE);
	}
	pango_attr_list_unref (attrs);

	pd->pages = g_array_new (FALSE, FALSE, sizeof (gchar *));
	g_array_append_val (pd->pages, pd->from);
	pd->next = pd->from;
	pd->top = 0.0;
	NEEDOPENBGL
}
/**
@brief callback for "paginate" signal on @a po
Determines where the pages start. This is called repeatedly until it returns TRUE.

@param po the print operation data
@param context UNUSED print context for the job
@param pd data struct for the print job

@return TRUE when all pages are known
*/
static gboolean _e2_print_paginate_cb (GtkPrintOperation *po,
	GtkPrintContext *context, PrintData *pd)
{
	gint count;
	NEEDCLOSEBGL
	for (count = 0; count < PAGINATE_CHUNK && pd->next < pd->to; count++)
	{
		const gchar *start = pd->next;
		pd->next = _e2_print_set_paragraph (pd, start, pd->to);
		gint lines = pango_layout_get_line_count (pd->lo_line);
		gint i;
		for (i = 0; i < lines; i++)
		{
#ifdef USE_GTK2_10	//pango 1.16
			PangoLayoutLine *line = pango_layout_get_line_readonly (pd->lo_line, i);
#else
			PangoLayoutLine *line = pango_layout_get_line (pd->lo_line, i);
#endif
			PangoRectangle rect;
			pango_layout_line_get_extents (line, NULL, &rect);
			gdouble height = (gdouble) rect.height / PANGO_SCALE;
			if (pd->top > 0.0 && pd->top + height > pd->page_height)
			{	//there's no more room on this page
				const gchar *page = start + line->start_index;
				g_array_append_val (pd->pages, page);
				pd->top = 0.0;
			}
			pd->top += height;
		}
		pd->top += pd->extra_height;
	}
	NEEDOPENBGL
	if (pd->next < pd->to)
		return FALSE;

	//GTK selects the wanted ones of these pages
	gtk_print_operation_set_n_pages (po, pd->pages->len);
	const gchar *cursor = pd->text + pd->start;
	guint current = 0;
	while (current + 1 < pd->pages->len
			&& g_array_index (pd->pages, const gchar *, current + 1) <= cursor)
		current++;
	gtk_print_operation_set_current_page (po, current);
	return TRUE;
}
/**
@brief callback for "draw-page" signal on @a po
Renders a page onto the cairo context obtained from @a context

@param po UNUSED the print operation data
@param context print context for the operation
@param page_num 0-based index of the page
@param pd data struct for the print job

@return
*/
static void _e2_print_draw_page_cb (GtkPrintOperation *po,
	GtkPrintContext *context, gint page_num, PrintData *pd)
{
	if (page_num < 0 || page_num >= (gint) pd->pages->len)
		return;

	NEEDCLOSEBGL
	cairo_t *cr = gtk_print_context_get_cairo_context (context);
	if (printheader)
	{
		gint number_width = 0;
		if (pd->pages->len > 1)
		{
			gchar *page_text = g_strdup_printf ("%d / %u", page_num + 1, pd->pages->len);
			pango_layout_set_text (pd->lo_pagenum, page_text, -1);
			g_free (page_text);
			pango_layout_get_size (pd->lo_pagenum, &number_width, NULL);
			cairo_move_to (cr, pd->page_width - (gdouble) number_width / PANGO_SCALE,
				- HEADER_POINTS); //above the top of text
			pango_cairo_show_layout (cr, pd->lo_pagenum);
			number_width += 12 * PANGO_SCALE;	//some space between
		}
		pango_layout_set_width (pd->lo_name,
			MAX (0, pd->page_width * PANGO_SCALE - number_width));
		cairo_move_to (cr, 0.0, - HEADER_POINTS);
		pango_cairo_show_layout (cr, pd->lo_name);
	}

	const gchar *next = g_array_index (pd->pages, const gchar *, page_num);
	const gchar *stop = (page_num + 1 < (gint) pd->pages->len) ?
		g_array_index (pd->pages, const gchar *, page_num + 1) : pd->to;
	gdouble top = 0.0;
	while (next < stop)
	{
		gint height;
		next = _e2_print_set_paragraph (pd, next, stop);
		cairo_move_to (cr, 0.0, top);
		pango_cairo_show_layout (cr, pd->lo_line);
		pango_layout_get_size (pd->lo_line, NULL, &height);
		top += (gdouble) height / PANGO_SCALE + pd->extra_height;
	}
	NEEDOPENBGL
}
/**
@brief callback for "done" signal on @a po

@param po the print operation data
@param result enumerator of result of the print job
@param pd data struct for the print job

@return
*/
static void _e2_print_done_cb (GtkPrintOperation *po,
	GtkPrintOperationResult result, PrintData *pd)
{
	if (result == GTK_PRINT_OPERATION_RESULT_APPLY)
	{
		g_object_unref (G_OBJECT (print_settings));
		print_settings = gtk_print_operation_get_print_settings (po);
		g_object_ref (G_OBJECT (print_settings));
	}
	else if (result == GTK_PRINT_OPERATION_RESULT_ERROR)
	{
		GError *error;
		gtk_print_operation_get_error (po, &error);
		NEEDCLOSEBGL
		e2_output_print_error (error->message, FALSE);
		NEEDOPENBGL
		g_error_free (error);
	}
	g_object_unref (G_OBJECT (po));
	//CHECKME other object cleanups ?
	_e2_print_data_free (pd);
}
/**
@brief asynchronously print currently-selected text or all text if no selection

@param menuitem UNUSED the activated widget in a dialog context-menu, or NULL
@param rt runtime struct to work on

@return
*/
void e2_dialog_print_cb (GtkMenuItem *menuitem, E2_ViewDialogRuntime *rt)
{
	PrintData *pd;
	GtkPrintOperation *po;
	GtkPrintOperationResult res;
	gchar *base;

	NEEDCLOSEBGL
	pd = g_slice_new0 (PrintData);
	GtkTextIter start, end, first, last;
	gchar *before, *selected, *after;
	//both are at the cursor if nothing is selected
	gtk_text_buffer_get_selection_bounds (rt->textbuffer, &start, &end);
	gtk_text_buffer_get_bounds (rt->textbuffer, &first, &last);
	before = gtk_text_buffer_get_text (rt->textbuffer, &first, &start, FALSE);
	selected = gtk_text_buffer_get_text (rt->textbuffer, &start, &end, FALSE);
	after = gtk_text_buffer_get_text (rt->textbuffer, &end, &last, FALSE);
	pd->start = strlen (before);
	pd->end = pd->start + strlen (selected);
	pd->text = g_strconcat (before, selected, after, NULL);
	g_free (before);
	g_free (selected);
	g_free (after);
	pd->title = F_DISPLAYNAME_FROM_LOCALE (rt->localpath);
	if (pd->title == rt->localpath)
		pd->title = g_strdup (pd->title);
	_e2_print_get_style (rt->textview, pd);

	if (print_settings == NULL)
		print_settings = gtk_print_settings_new (); //cleaned in e2_print_clear()
	if (page_setup == NULL)
	{
		page_setup = gtk_page_setup_new ();	/* never cleaned */
		gtk_page_setup_set_top_margin (page_setup, 25.0, GTK_UNIT_MM);
		gtk_page_setup_set_bottom_margin (page_setup, 20.0, GTK_UNIT_MM);
		gtk_page_setup_set_left_margin (page_setup, 20.0, GTK_UNIT_MM); /* may be altered later */
		gtk_page_setup_set_right_margin (page_setup, 20.0, GTK_UNIT_MM);
	}

	po = gtk_print_operation_new ();
	gtk_print_operation_set_print_settings (po, print_settings);
	gtk_print_operation_set_default_page_setup (po, page_setup);
	gtk_print_operation_set_allow_async (po, TRUE);
//	gtk_print_operation_set_use_full_page (po, gboolean use_full); default FALSE
	gtk_print_operation_set_current_page (po, 0); /* enable current-page selection */

	gtk_print_operation_set_unit (po, GTK_UNIT_POINTS);

	gboolean has_selection = (pd->start != pd->end);
#ifdef USE_GTK2_18
	gtk_print_operation_set_embed_page_setup (po, TRUE);
	gtk_print_operation_set_support_selection (po, TRUE);
	gtk_print_operation_set_has_selection (po, has_selection);
#endif
	if (has_selection)
		gtk_print_settings_set_print_pages (print_settings, GTK_PRINT_PAGES_SELECTION);
	else if (gtk_print_settings_get_print_pages (print_settings) == GTK_PRINT_PAGES_SELECTION)
		//from a former job
		gtk_print_settings_set_print_pages (print_settings, GTK_PRINT_PAGES_ALL);

	base = g_path_get_basename (pd->title);
	gtk_print_operation_set_job_name (po, base);
	g_free (base);

	gtk_print_operation_set_custom_tab_label (po, _("Preferences"));

	g_signal_connect (G_OBJECT (po), "create-custom-widget",
		G_CALLBACK (_e2_print_get_custom_tab_cb), pd);
	g_signal_connect (G_OBJECT (po), "custom-widget-apply",
		G_CALLBACK (_e2_print_apply_extras_cb), pd);
	g_signal_connect (G_OBJECT (po), "begin-print",
		G_CALLBACK (_e2_print_begin_cb), pd);
	g_signal_connect (G_OBJECT (po), "paginate",
		G_CALLBACK (_e2_print_paginate_cb), pd);
	g_signal_connect (G_OBJECT (po), "draw-page",
		G_CALLBACK (_e2_print_draw_page_cb), pd);
//	g_signal_connect (G_OBJECT (po), "status-changed",
//		G_CALLBACK (_e2_print_status_change_cb), pd);

	res = gtk_print_operation_run (po,
		GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG,
		GTK_WINDOW (rt->dialog), NULL);
	switch (res)
	{
	case GTK_PRINT_OPERATION_RESULT_IN_PROGRESS:
		g_signal_connect (G_OBJECT (po), "done",
			G_CALLBACK (_e2_print_done_cb), pd);
		return;
	case GTK_PRINT_OPERATION_RESULT_APPLY:
		g_object_unref (G_OBJECT (print_settings));
		print_settings = gtk_print_operation_get_print_settings (po);
		g_object_ref (G_OBJECT (print_settings));
		break;
	case GTK_PRINT_OPERATION_RESULT_ERROR:
	{
		GError *error;
		gtk_print_operation_get_error (po, &error);
		e2_output_print_error (error->message, FALSE);
		g_error_free (error);
	}
		break;
	default:
		break;
	}

	NEEDOPENBGL
	g_object_unref (G_OBJECT (po));
	_e2_print_data_free (pd);
}

void e2_print_clear (void)
{
	if (print_settings != NULL)
		g_object_unref (G_OBJECT (print_settings));
	if (page_setup != NULL)
		g_object_unref (G_OBJECT (page_setup));
}

#endif //ndef SIMPLEPRINT
#endif //def USE_GTK2_10
