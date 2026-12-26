/* Text for the output pane, with control characters and sequences as printed by commands */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_fileview.h"
#include "e2_output.h"
#include <locale.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>

static const gchar *current = "start";
static guint failures = 0;

/* Print the parts one after another. The new text must be EXPECTED, where the
 * styles are shown like "<Fcolor1 bold>red<> plain" */
static void expect (const gchar *expected, const gchar *first, ...)
{
	static guint count = 0;
	gchar *origin = g_strdup_printf ("test%u", count++);
	GtkTextBuffer *buffer = app.tab.buffer;
	GtkTextIter iter, end;
	const gchar *part;
	va_list args;
	/* start with an empty line, and nothing pending */
	gtk_text_buffer_set_text (buffer, "", -1);
	va_start (args, first);
	for (part = first; part != NULL; part = va_arg (args, const gchar *))
	{
		gchar *copy = g_strdup (part);
		e2_output_print (&app.tab, copy, origin, FALSE, NULL);
		g_free (copy);
	}
	va_end (args);

	GString *found = g_string_new (NULL);
	gchar *styles = g_strdup ("");
	gtk_text_buffer_get_bounds (buffer, &iter, &end);
	while (!gtk_text_iter_is_end (&iter))
	{
		GString *now = g_string_new (NULL);
		GSList *tags = gtk_text_iter_get_tags (&iter), *tag;
		for (tag = tags; tag != NULL; tag = tag->next)
		{
			gchar *name;
			g_object_get (tag->data, "name", &name, NULL);
			g_string_append_printf (now, "%s%s", (now->len > 0) ? " " : "", name);
			g_free (name);
		}
		g_slist_free (tags);
		if (strcmp (now->str, styles))
			g_string_append_printf (found, "<%s>", now->str);
		g_free (styles);
		styles = g_string_free (now, FALSE);
		g_string_append_unichar (found, gtk_text_iter_get_char (&iter));
		gtk_text_iter_forward_char (&iter);
	}
	g_free (styles);
	if (strcmp (found->str, expected))
	{
		gchar *one = g_strescape (found->str, NULL), *two = g_strescape (expected, NULL);
		g_printerr ("%s: \"%s\" instead of \"%s\"\n", current, one, two);
		g_free (one);
		g_free (two);
		failures++;
	}
	g_string_free (found, TRUE);
	g_free (origin);
}

static void check_colors (void)
{
	expect ("<Fcolor1>red<> plain", "\033[31mred\033[0m plain", NULL);
	expect ("<Fcolor1>red<> plain", "\033[31mred\033[m plain", NULL);
	expect ("<Fcolor9>red<> plain", "\033[1;31mred\033[0m plain", NULL);
	expect ("<Fcolor208>x<Bcolor17>y<>z", "\033[38;5;208mx\033[0m\033[48;5;17my\033[0mz", NULL);
	/* direct colors become similar ones */
	expect ("<Fcolor196>x<>y", "\033[38;2;255;0;0mx\033[0my", NULL);
	expect ("<Bcolor16>x<>y", "\033[48;2;3;4;1mx\033[0my", NULL);
	expect ("<Fcolor244>x<>y", "\033[38;2;127;129;128mx\033[0my", NULL);
	expect ("<Fcolor196>x<>y", "\033[38:2::255:0:0mx\033[0my", NULL);
	expect ("<uline>x<>y", "\033[4:3mx\033[0my", NULL);
	/* without anything after the text */
	expect ("a <Fcolor2>one two", "a \033[32mone", " two", NULL);
	/* normal weight, but still the color */
	expect ("<Fcolor9>a<Fcolor1>b", "\033[31;1ma\033[22mb", NULL);
	expect ("<bold>a<bold uline>b<uline>c", "\033[1ma\033[4mb\033[22mc\033[24m", NULL);
	expect ("<Fcolor2 Bcolor1>a<Fcolor1 Bcolor2>b<Fcolor2 Bcolor1>c",
		"\033[31;42;7ma\033[27mb\033[7mc\033[0m", NULL);
	expect ("<Fcolor20>a<Fcolor20 Bcolor30>b",
		"\033[38;5;20ma\033[48;5;30mb\033[0m", NULL);
	/* what grep prints */
	expect ("<Fcolor9>match<> rest", "\033[01;31m\033[Kmatch\033[m\033[K rest", NULL);
	/* parts of a sequence */
	expect ("a<Fcolor1>b<>c", "a\033", "[31mb\033[", "0mc", NULL);
	expect ("a<Fcolor1>b<>c", "a\033[3", "1mb", "\033[0m", "c", NULL);
	expect ("<Fcolor1>b<Fcolor2>c<>d", "\033[31mb\033[0m\033", "[32mc\033[0m", "d", NULL);
}

static void check_sequences (void)
{
	/* others aren't shown */
	expect ("ab", "a\033[2Kb", NULL);
	expect ("ab", "a\033[?25lb", NULL);
	expect ("ab", "a\033(B\033[mb", NULL);
	expect ("ab", "a\033]0;title\007b", NULL);
	expect ("ab", "a\033]8;;http://x/\033\\b", NULL);
	expect ("ab m", "a\033[Kb m", NULL);
}

static void check_returns (void)
{
	expect ("one\nthree", "one\ntwo\rthree", NULL);
	expect ("20%", "10%\r", "20%", NULL);
	expect ("20%", "10%\r20%", NULL);
	expect ("20%", "10%\r\033[K20%", NULL);
	expect ("<Fcolor2>20%", "\033[32m10%\r20%\r", "\033[32m20%\033[0m", NULL);
	expect ("20%\ndone", "10%\r20%\r", "\033[0m\ndone", NULL);
	expect ("20%\ndone", "10%\r20%\r\033[0m\ndone", NULL);
	expect ("20%\ndone", "10%\r", "\r", "20%\r\r", "\r", "\ndone", NULL);
	expect ("one\r\ntwo", "one\r\r\ntwo", NULL);
	expect ("one\n<Fcolor1>blue", "one\n\033[31mtwo\rblue\033[0m", NULL);
	expect ("one\r\ntwo\n", "one\r\ntwo\n", NULL);
	expect ("ac", "ab\bc", NULL);
	expect ("ac", "ab", "\bc", NULL);
	expect ("c", "ab", "\b\b\b\bc", NULL);
	expect ("a\nc", "a\nb\b\b\bc", NULL);
	expect ("a\nc", "a\nb", "\b\b\bc", NULL);
	expect ("a<Fcolor1>c", "ab\033[31m\bc\033[0m", NULL);
	expect ("\303\244c", "\303\244\303\266\bc", NULL);
}

/* Messages which start on their own lines */
static void check_lines (void)
{
	GtkTextIter start, end;
	const gchar *messages[] =
	{
		"plain", "plain",
		"bad \377 byte", "bad \303\277 byte",
		"\033[1mbold\033[0m text", "bold text",
		"part\033[3", "part",
		"all\r", "all",
	};
	guint i;
	for (i = 0; i < G_N_ELEMENTS (messages); i += 2)
	{
		gtk_text_buffer_set_text (app.tab.buffer, "", -1);
		e2_output_print (&app.tab, (gchar *) "command output", (gchar *) "123", FALSE, NULL);
		gchar *copy = g_strdup (messages[i]);
		e2_output_print (&app.tab, copy, NULL, TRUE, "bold", NULL);
		g_free (copy);
		gtk_text_buffer_get_bounds (app.tab.buffer, &start, &end);
		gchar *text = gtk_text_buffer_get_text (app.tab.buffer, &start, &end, FALSE);
		gchar *expected = g_strdup_printf ("command output\n%s\n", messages[i + 1]);
		if (strcmp (text, expected))
		{
			g_printerr ("message %u: \"%s\"\n", i, text);
			failures++;
		}
		g_free (expected);
		g_free (text);
	}
	/* output of two commands at the same time, the later one is below */
	GtkTextBuffer *buffer = app.tab.buffer;
	gtk_text_buffer_set_text (buffer, "", -1);
	e2_output_print (&app.tab, (gchar *) "10%\r", (gchar *) "124", FALSE, NULL);
	e2_output_print (&app.tab, (gchar *) "\033[31mother", (gchar *) "125", FALSE, NULL);
	e2_output_print (&app.tab, (gchar *) "20%\r", (gchar *) "124", FALSE, NULL);
	e2_output_print (&app.tab, (gchar *) " text", (gchar *) "125", FALSE, NULL);
	e2_output_print (&app.tab, (gchar *) "returned", (gchar *) "124", TRUE, "small", NULL);
	gtk_text_buffer_get_bounds (buffer, &start, &end);
	gchar *text = gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
	if (strcmp (text, "20%\nreturned\n\nother text"))
	{
		g_printerr ("two commands: \"%s\"\n", text);
		failures++;
	}
	g_free (text);
}

/* The item which includes the character at the | in TEXT */
static void item (const gchar *text, const gchar *expected)
{
	GtkTextBuffer *buffer = app.tab.buffer;
	gchar **parts = g_strsplit (text, "|", 2);
	gchar *joined = g_strconcat (parts[0], parts[1], NULL);
	GtkTextIter iter;
	gtk_text_buffer_set_text (buffer, joined, -1);
	gtk_text_buffer_get_iter_at_offset (buffer, &iter, g_utf8_strlen (parts[0], -1));
	gtk_text_buffer_place_cursor (buffer, &iter);
	while (gtk_events_pending ())
		gtk_main_iteration ();
	gchar *found = e2_output_get_active_text (TRUE);
	if (g_strcmp0 (found, expected))
	{
		g_printerr ("%s: '%s' instead of '%s'\n", text, found, expected);
		failures++;
	}
	g_free (found);
	g_free (joined);
	g_strfreev (parts);
}

static void check_items (void)
{
	item ("one tw|o three", "two");
	item ("|one two", "one");
	item ("see /tmp/a|-b.c for", "/tmp/a-b.c");
	item ("cd | /tmp", NULL);
	item ("cd |/ or others", "/");
	item ("a |- b", "-");
	item ("a \342\202\254/\304\261|x\342\202\254b/ b", "\342\202\254/\304\261x\342\202\254b/");
	item ("say |'...' now", "...");
	item ("last |/tmp/", "/tmp/");
	item ("say |\"", NULL);
	e2_option_set_from_string ("output-select-separators", (gchar *) ":=");
	item ("file.c|:12: error", "file.c");
	item ("fil|e.c:12: error", "file.c");
	item ("name=|value: x", "value");
}

static void click (GdkEventType type, guint32 time)
{
	gboolean handled;
	GdkEvent *event = gdk_event_new (type);
	event->button.window = g_object_ref (gtk_text_view_get_window (app.tab.text, GTK_TEXT_WINDOW_TEXT));
	event->button.button = 1;
	event->button.x = event->button.y = 5;
	event->button.time = time;
#if GTK_CHECK_VERSION(3,0,0)
	gdk_event_set_device (event, gdk_seat_get_pointer (gdk_display_get_default_seat (gdk_display_get_default ())));
#else
	event->button.device = gdk_device_get_core_pointer ();
#endif
	/* only the program's handler */
	guint id = g_signal_lookup ("button-press-event", GTK_TYPE_TEXT_VIEW);
	g_signal_handlers_block_matched (app.tab.text, G_SIGNAL_MATCH_ID | G_SIGNAL_MATCH_DATA,
		id, 0, NULL, NULL, NULL);
	g_signal_emit_by_name (app.tab.text, "button-press-event", event, &handled);
	g_signal_handlers_unblock_matched (app.tab.text, G_SIGNAL_MATCH_ID | G_SIGNAL_MATCH_DATA,
		id, 0, NULL, NULL, NULL);
	gdk_event_free (event);
}

/* The selection is restored by the second click. The text may change between the clicks */
static void check_clicks (void)
{
	guint i;
	GtkTextIter start, end;
	for (i = 0; i < 3; i++)
	{
		gtk_text_buffer_set_text (app.tab.buffer, "some text to select", -1);
		gtk_text_buffer_get_iter_at_offset (app.tab.buffer, &start, 5);
		gtk_text_buffer_get_iter_at_offset (app.tab.buffer, &end, 9);
		gtk_text_buffer_select_range (app.tab.buffer, &start, &end);
		click (GDK_BUTTON_PRESS, 100000 * (i + 1));
		gtk_text_buffer_get_start_iter (app.tab.buffer, &start);
		gtk_text_buffer_place_cursor (app.tab.buffer, &start);
		if (i == 1)
			e2_output_print (&app.tab, (gchar *) "more\n", NULL, TRUE, NULL);
		else if (i == 2)
		{
			OPENBGL
			e2_action_run_simple_from ("output.clear", NULL, app.main_window);
			CLOSEBGL
		}
		click (GDK_BUTTON_PRESS, 100000 * (i + 1) + 1);
		gchar *text = gtk_text_buffer_get_selection_bounds (app.tab.buffer, &start, &end) ?
			gtk_text_buffer_get_text (app.tab.buffer, &start, &end, FALSE) : NULL;
		if (g_strcmp0 (text, (i == 2) ? NULL : "text"))
		{
			g_printerr ("click %u selects '%s'\n", i, text);
			failures++;
		}
		g_free (text);
	}
}

static gboolean output_action (const gchar *name, const gchar *arg)
{
	OPENBGL
	gboolean done = e2_action_run_simple_from ((gchar *) name, (gpointer) arg, app.main_window);
	CLOSEBGL
	while (gtk_events_pending ())
		gtk_main_iteration ();
	return done;
}

#ifndef E2_VTE
static void check_tabs (void)
{
	output_action ("output.add", NULL);
	output_action ("output.add", NULL);
	g_assert_cmpuint (app.tab.labelnum, ==, 3);
	/* the numbers aren't changed when a tab is closed */
	g_assert (output_action ("output.focus", "2"));
	g_assert_cmpuint (app.tab.labelnum, ==, 2);
	output_action ("output.delete", NULL);
	g_assert_cmpuint (app.tab.labelnum, ==, 1);
	g_assert (!output_action ("output.focus", "2"));
	g_assert (output_action ("output.focus", "3"));
	g_assert_cmpuint (app.tab.labelnum, ==, 3);

	/* drag the tab out, as done by GTK */
	GtkWidget *book = app.outbook, *child = app.tab.scroll;
	GtkNotebook *other = NULL;
	g_signal_emit_by_name (book, "create-window", child, 50, 50, &other);
	g_assert (other != NULL);
	g_object_ref (child);
	GtkWidget *label = g_object_ref (gtk_notebook_get_tab_label (GTK_NOTEBOOK (book), child));
	gtk_container_remove (GTK_CONTAINER (book), child);
	gtk_notebook_append_page (other, child, label);
	while (gtk_events_pending ())
		gtk_main_iteration ();
	e2_output_print (&app.tab, (gchar *) "in window", NULL, TRUE, NULL);
	/* and close its window */
	GtkWidget *window = gtk_widget_get_toplevel (GTK_WIDGET (other));
	gboolean handled;
	GdkEvent *event = gdk_event_new (GDK_DELETE);
	event->any.window = g_object_ref (gtk_widget_get_window (window));
	g_signal_emit_by_name (window, "delete-event", event, &handled);
	gdk_event_free (event);
	g_assert (!handled);
	gtk_widget_destroy (window);
	g_assert (gtk_widget_get_parent (child) == book);
	g_assert (gtk_notebook_get_tab_detachable (GTK_NOTEBOOK (book), child));
	g_assert (gtk_notebook_get_tab_reorderable (GTK_NOTEBOOK (book), child));
	g_object_unref (label);
	g_object_unref (child);
	output_action ("output.focus", "1");
	output_action ("output.focus", "3");
	output_action ("output.delete", NULL);
	e2_output_print (&app.tab, (gchar *) "in first", NULL, TRUE, NULL);
}
#endif

static void settle (void)
{
	guint i;
	for (i = 0; i < 40; i++)
	{
		while (gtk_events_pending ())
			gtk_main_iteration ();
		OPENBGL
		g_usleep (5000);
		CLOSEBGL
	}
}

/* The height of the pane, and the message in the status line */
static void check_window (void)
{
	E2_WindowRuntime *rt = &app.window;
	guint i;
#ifndef E2_VTE
	GtkAdjustment *adjustments[3];
	gdouble before[3];
	output_action ("output.adjust_ratio", "0.5");
	for (i = 0; i < 3; i++)
	{
		guint line;
		if (i > 0)
			output_action ("output.add", NULL);
		for (line = 0; line < 300; line++)
			e2_output_print (&app.tab, (gchar *) "text", NULL, TRUE, NULL);
		adjustments[i] = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (app.tab.scroll));
		settle ();
		gtk_adjustment_set_value (adjustments[i], 1000 * (i + 1));
		settle ();
	}
	for (i = 0; i < 3; i++)
		before[i] = gtk_adjustment_get_value (adjustments[i]);
	GtkAllocation old, new;
	gtk_widget_get_allocation (app.outbook, &old);
	output_action ("output.adjust_ratio", "0.4");
	settle ();
	gtk_widget_get_allocation (app.outbook, &new);
	/* the text moves the same way in all tabs */
	gdouble moved = gtk_adjustment_get_value (adjustments[2]) - before[2];
	g_assert_cmpint (old.height, >, new.height + 10);
	g_assert_cmpfloat (moved, ==, old.height - new.height);
	for (i = 0; i < 2; i++)
		g_assert_cmpfloat (gtk_adjustment_get_value (adjustments[i]) - before[i], ==, moved);
	/* the end remains visible */
	for (i = 0; i < 4; i++)
	{
		gdouble end = gtk_adjustment_get_upper (adjustments[2]) - gtk_adjustment_get_page_size (adjustments[2]);
		if (i == 0)
			gtk_adjustment_set_value (adjustments[2], end);
		else
			g_assert_cmpfloat (gtk_adjustment_get_value (adjustments[2]), ==, end);
		output_action ("output.adjust_ratio", (i & 1) ? "0.5" : "0.3");
		settle ();
	}
#endif

	/* a decimal point is needed also if the locale has a comma */
	gchar *locale = g_strdup (setlocale (LC_NUMERIC, NULL));
	if (setlocale (LC_NUMERIC, "de_DE.UTF-8") == NULL)
		g_print ("without another locale\n");
	g_assert (output_action ("output.adjust_ratio", "0.25"));
	settle ();
	g_assert_cmpfloat (ABS (rt->output_paned_ratio - 0.75), <, 0.02);
	g_assert (output_action ("panes.adjust_ratio", "0.25,0.75"));
	settle ();
	g_assert_cmpfloat (ABS (rt->panes_paned_ratio - 0.25), <, 0.02);
	g_assert (!output_action ("panes.adjust_ratio", "nan"));
	g_assert (!output_action ("panes.adjust_ratio", "2"));
	setlocale (LC_NUMERIC, locale);
	g_free (locale);

	/* only the last message is shown */
	const gchar *messages[] = { "one", "two", "three" };
	for (i = 0; i < 3; i++)
	{
		GList *children, *item;
		guint labels = 0;
		OPENBGL
		e2_window_show_status_message (messages[i]
#ifdef USE_GTK2_20
			, i < 2
#endif
			);
		CLOSEBGL
		children = gtk_container_get_children (GTK_CONTAINER (app.status_bar_box3));
		for (item = children; item != NULL; item = item->next)
			if (GTK_IS_LABEL (item->data))
			{
				labels++;
				g_assert_cmpstr (gtk_label_get_text (item->data), ==, messages[i]);
			}
		g_list_free (children);
		g_assert_cmpuint (labels, ==, 1);
	}
	OPENBGL
	e2_window_clear_status_message ();
	CLOSEBGL
	settle ();
	g_assert (!gtk_widget_get_visible (app.status_bar_box3));
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"colors", check_colors},
	{"sequences", check_sequences},
	{"returns", check_returns},
	{"lines", check_lines},
	{"items", check_items},
	{"clicks", check_clicks},
#ifndef E2_VTE
	{"tabs", check_tabs},
#endif
	{"window", check_window},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| g_atomic_int_get (&app.pane1.view.listcontrols.cd_working))
		return TRUE;
	guint i;
	const gchar *only = g_getenv ("E2_OUTPUT_CHECK");
	CLOSEBGL
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
		if (only == NULL || !strcmp (checks[i].name, only))
		{
			current = checks[i].name;
			checks[i].run ();
			g_print ("%s: checked\n", checks[i].name);
		}
	OPENBGL
	if (failures > 0)
		g_error ("%u failures", failures);
	g_print ("output checks passed\n");
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
