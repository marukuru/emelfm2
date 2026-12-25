/* Text for the output pane, with control characters and sequences as printed by commands */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_fileview.h"
#include "e2_output.h"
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
