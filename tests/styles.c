/* Fonts and colors from the configuration must have an effect. */
#define _GNU_SOURCE
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_command_line.h"
#include "e2_fileview.h"
#include "e2_option.h"
#include "e2_output.h"
#include "e2_utils.h"
#include "e2_widget.h"
#include <string.h>

/* Expects BGL closed, like all functions here */
static void pump (void)
{
	while (gtk_events_pending ())
		gtk_main_iteration ();
	OPENBGL
	g_usleep (10000);
	CLOSEBGL
}

static void check_font (GtkWidget *widget, const gchar *family, gint size)
{
	PangoFontDescription *font;
#ifdef USE_GTK3_0
	gtk_style_context_get (gtk_widget_get_style_context (widget), GTK_STATE_FLAG_NORMAL,
		"font", &font, NULL);
#else
	font = pango_font_description_copy (gtk_widget_get_style (widget)->font_desc);
#endif
	g_assert_cmpstr (pango_font_description_get_family (font), ==, family);
	/* in GTK 3 it's converted to pixels and back */
	if (pango_font_description_get_size_is_absolute (font))
		size = size * 96 / 72;
	g_assert_cmpint (pango_font_description_get_size (font) / (gdouble) PANGO_SCALE + 0.5, ==, size);
	pango_font_description_free (font);
}

/* Get the text color, or that of the background, as a string */
static gchar *get_color (GtkWidget *widget, gboolean background)
{
#ifdef USE_GTK3_0
	GdkRGBA *found, color;
	GtkStyleContext *context = gtk_widget_get_style_context (widget);
	gtk_style_context_save (context);
	gtk_style_context_set_state (context, GTK_STATE_FLAG_NORMAL);
	gtk_style_context_get (context, GTK_STATE_FLAG_NORMAL,
		background ? "background-color" : "color", &found, NULL);
	gtk_style_context_restore (context);
	color = *found;
	gdk_rgba_free (found);
	return e2_utils_color2str (&color);
#else
	GtkStyle *style = gtk_widget_get_style (widget);
	return e2_utils_color2str (background ? &style->bg[GTK_STATE_NORMAL] :
		GTK_IS_LABEL (widget) ? &style->fg[GTK_STATE_NORMAL] : &style->text[GTK_STATE_NORMAL]);
#endif
}

static void check_color (GtkWidget *widget, gboolean background, const gchar *expected)
{
	gchar *color = get_color (widget, background);
	g_assert_cmpstr (color, ==, expected);
	g_free (color);
}

static void check_strings (void)
{
	const gchar *colors[] = {"#000000", "#006400", "#0F100F", "#FF0000", "#FFFFFF", "#7B2C01"};
	guint i;
	for (i = 0; i < G_N_ELEMENTS (colors); i++)
	{
		GDKCOLOR color;
#ifdef USE_GTK3_0
		g_assert_true (gdk_rgba_parse (&color, colors[i]));
#else
		g_assert_true (gdk_color_parse (colors[i], &color));
#endif
		gchar *text = e2_utils_color2str (&color);
		g_assert_cmpstr (text, ==, colors[i]);
		g_free (text);
	}
}

static void check_output (void)
{
	/* the names of many families include spaces */
	const struct { gchar *name; const gchar *family; gint size; } fonts[] = {
		{"Sans 14", "Sans", 14}, {"DejaVu Sans Mono 17", "DejaVu Sans Mono", 17}, {"Serif 9", "Serif", 9}};
	guint i;
	e2_option_bool_set ("custom-output-font", TRUE);
	for (i = 0; i < G_N_ELEMENTS (fonts); i++)
	{
		e2_option_str_set_direct (e2_option_get ("output-font"), fonts[i].name);
		e2_output_update_style ();
		pump ();
		check_font (GTK_WIDGET (app.tab.text), fonts[i].family, fonts[i].size);
	}
}

static void check_entry (void)
{
	GtkWidget *window = gtk_window_new (GTK_WINDOW_TOPLEVEL);
	GtkWidget *entry = gtk_entry_new ();
	guint i;
	gtk_container_add (GTK_CONTAINER (window), entry);
	gtk_widget_show_all (window);
	pump ();
	gchar *before = get_color (entry, FALSE);
	e2_option_bool_set ("dir-line-history-auto", FALSE);
	for (i = 0; i < 3; i++)
	{
		e2_command_line_highlight (entry, TRUE);
		check_color (entry, FALSE, "#006400");	/* the default is "dark green" */
		e2_command_line_highlight (entry, i > 0);
		check_color (entry, FALSE, (i > 0) ? "#006400" : before);
		e2_command_line_highlight (entry, FALSE);
		check_color (entry, FALSE, before);
	}
	g_free (before);
	gtk_widget_destroy (window);
}

static GtkWidget *get_header (ViewInfo *view)
{
	GtkTreeViewColumn *column = gtk_tree_view_get_column (GTK_TREE_VIEW (view->treeview), 0);
	return gtk_widget_get_ancestor (gtk_tree_view_column_get_widget (column), GTK_TYPE_BUTTON);
}

static void check_headers (void)
{
	guint i;
	e2_option_sel_set ("active-pane-signal", 0);
	e2_option_color_set_str ("color-active-pane", "#0A64FF");
	for (i = 0; i < 4; i++)
	{
		e2_pane_flag_active ();
		pump ();
		check_color (get_header (curr_view), TRUE, "#0A64FF");
		gchar *color = get_color (get_header (other_view), TRUE);
		g_assert_cmpstr (color, !=, "#0A64FF");
		g_free (color);
		OPENBGL
		e2_pane_activate_other ();
		CLOSEBGL
		pump ();
	}
}

static gboolean tick (gpointer data)
{
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| g_atomic_int_get (&curr_view->listcontrols.cd_working)
		|| g_atomic_int_get (&curr_view->listcontrols.refresh_working))
		return TRUE;
	CLOSEBGL
	check_strings ();
	check_output ();
	check_entry ();
	check_headers ();
	OPENBGL
	g_print ("style checks passed\n");
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (300, tick, NULL);
}
