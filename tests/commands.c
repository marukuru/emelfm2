/* Run commands, and check what's shown in the output pane. */
#include "emelfm2.h"
#include "e2_command.h"
#include "e2_action.h"
#include "e2_option.h"
#include "e2_task.h"
#include "e2_utils.h"
#include <glib/gstdio.h>

static guint step;
static gint64 deadline;

static gchar *log_text (void)
{
	GtkTextIter start, end;
	gtk_text_buffer_get_bounds (app.tab.buffer, &start, &end);
	return gtk_text_buffer_get_text (app.tab.buffer, &start, &end, FALSE);
}
static gint run (const gchar *command)
{
	return e2_command_run ((gchar *) command, E2_COMMAND_RANGE_DEFAULT, app.main_window);
}
static void clear_log (void)
{
	e2_action_run_simple_from ("output.clear", NULL, app.main_window);
}
/* TRUE if the output has all of the text, or stops the test after a while */
static gboolean shown (const gchar *text)
{
	gchar *log = log_text ();
	gboolean found = strstr (log, text) != NULL;
	if (!found && g_get_monotonic_time () > deadline)
		g_error ("Step %u: \"%s\" is missing in\n%s", step, text, log);
	g_free (log);
	return found;
}
static void next (void)
{
	step++;
	deadline = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;
}

/* Send text to processes which don't want it. */
static gboolean check_input (void)
{
	static gboolean sent;
	switch (step)
	{
		case 0:
			clear_log ();
			run ("sh -c 'read x; echo got-$x; exec <&-; echo closed; sleep 1; echo end-$x'");
			next ();
			break;
		case 1:
		{
			E2_TaskRuntime *rt = e2_task_find_last_running_child (FALSE);
			if (!sent)
			{
				g_assert_nonnull (rt);
				gchar *command = g_strdup_printf ("%ld:some words", rt->pid);
				g_assert_cmpint (run (command), ==, 0);
				g_free (command);
				sent = TRUE;
			}
			if (!shown ("got-some words") || !shown ("closed"))
				break;
			gchar *command = g_strdup_printf ("%ld:more", rt->pid);
			g_assert_cmpint (run (command), ==, 1);
			g_free (command);
			g_assert_true (shown ("Failed writing to child"));
			next ();
			break;
		}
		case 2:
			if (!shown ("end-some words") || !shown ("returned '0'"))
				break;
			clear_log ();
			/* no output anymore, but it's still running */
			run ("sh -c 'exec >&- 2>&-; sleep 1; exit 3'");
			sent = FALSE;
			next ();
			break;
		case 3:
		{
			E2_TaskRuntime *rt = e2_task_find_last_running_child (FALSE);
#ifdef E2_NEW_COMMAND
			gboolean closed = rt != NULL && rt->ex.command.child_stdin_fd == -1;
#else
			gboolean closed = rt != NULL && rt->ex.command.to_child == NULL;
#endif
			if (closed && !sent)
			{
				gchar *command = g_strdup_printf ("%ld:more", rt->pid);
				g_assert_cmpint (run (command), ==, 1);
				g_free (command);
				g_assert_true (shown ("Failed writing to child"));
				sent = TRUE;
			}
			if (shown ("returned '3'"))
			{
				g_assert_true (sent);
				return TRUE;
			}
			break;
		}
	}
	return FALSE;
}

static void expect_value (const gchar *text, const gchar *expected)
{
	gchar *value = e2_utils_replace_vars ((gchar *) text, FALSE);
	g_assert_cmpstr (value, ==, expected);
	g_free (value);
}
static gboolean check_variables (void)
{
	g_setenv ("HOME", "/home", TRUE);
	g_setenv ("E2_ENVIRONMENT", "outside", TRUE);
	run ("v=short");
	run ("v_long=longer");
	run ("E2=wrong");
	expect_value ("$v ${v} $v/x ${v}x", "short short short/x shortx");
	expect_value ("$v_long ${v_long} $v_other ${v_other}", "longer longer $v_other ${v_other}");
	expect_value ("$E2_ENVIRONMENT ${E2_ENVIRONMENT} $E2", "outside outside wrong");
	/* the rest of the text remains, and quoting matters */
	expect_value ("a $E2_ENVIRONMENT b", "a outside b");
	expect_value ("\"$E2_ENVIRONMENT\" \"$v b\"", "\"outside\" \"short b\"");
	expect_value ("\"it's $v\" $v", "\"it's short\" short");
	expect_value ("$E2_ENVIRONMENT '$v' $v '$v'", "outside '$v' short '$v'");
	expect_value ("it\\'s $v \\\" ${v}", "it\\'s short \\\" short");
	expect_value ("\"it's\" ~", "\"it's\" /home");
	expect_value ("'~ ' ~", "'~ ' /home");
	run ("v=\"two  words \"");
	expect_value ("<${v}>", "<two  words >");
	run ("v = spaced");
	expect_value ("<${v}>", "<spaced>");
	/* incomplete or no quoting */
	run ("v=\"");
	expect_value ("<${v}>", "<\">");
	run ("v=\"\"");
	expect_value ("<${v}>", "<${v}>");
	run ("v=\"open");
	expect_value ("<${v}>", "<\"open>");
	run ("v=");
	expect_value ("<${v}>", "<${v}>");
	run ("v= ");
	clear_log ();
	run ("=");
	g_assert_true (shown ("v_long=longer"));
	gchar *log = log_text ();
	g_assert_null (strstr (log, "v=\n"));
	g_free (log);
	return TRUE;
}

/* Any bytes can be written. */
static gboolean check_output (void)
{
	const gchar *root = g_getenv ("E2_COMMANDS_TEST");
	if (step == 0)
	{
		clear_log ();
		gchar *command = g_strdup_printf ("python3 %s/bytes.py", root);
		run (command);
		g_free (command);
		next ();
	}
	else if (shown ("returned '0'"))
	{
		gchar *log = log_text ();
		g_assert_nonnull (strstr (log, "before-after\n"));
		g_assert_nonnull (strstr (log, "an \303\244\n"));
		g_assert_nonnull (strstr (log, "tail:"));
		guint count = 0, other = 0;
		const gchar *p;
		for (p = strstr (log, "<<<") + 3; *p != '>'; p = g_utf8_next_char (p))
			if (g_utf8_get_char (p) == 0x20AC)
				count++;
			else if (*p != '\n' && *p != 'x')
				other++;
		g_assert_cmpuint (other, ==, 0);
		g_assert_cmpuint (count, ==, 20000);
		g_free (log);
		return TRUE;
	}
	return FALSE;
}

/* The results of commands for which the program waits */
static gboolean check_results (void)
{
	g_assert_cmpint (run ("|true"), ==, 0);
	g_assert_cmpint (run ("|sh -c 'exit 5'"), ==, 5);
	clear_log ();
	gchar *command = g_strdup_printf ("|sh %s/killed.sh", g_getenv ("E2_COMMANDS_TEST"));
	g_assert_cmpint (run (command), ==, 137);
	g_free (command);
	g_assert_true (shown ("returned '137'"));
	g_assert_cmpint (run ("|e2-no-such-command"), ==, 127);
#ifndef E2_NEW_COMMAND	//that doesn't start anything then
	E2_TaskRuntime *rt = g_list_last (app.taskhistory)->data;
	g_assert_cmpint (rt->ex.command.exit, ==, 127);
#endif
	return TRUE;
}

static gboolean tick (gpointer unused)
{
	if (curr_view == NULL || curr_view->dir[0] == '\0'
		|| g_atomic_int_get (&app.pane1.view.listcontrols.cd_working)
		|| g_atomic_int_get (&app.pane2.view.listcontrols.cd_working)) return TRUE;
	static const struct { const gchar *name; gboolean (*check) (void); } parts[] =
	{
		{ "input", check_input },
		{ "variables", check_variables },
		{ "output", check_output },
		{ "results", check_results },
	};
	const gchar *wanted = g_getenv ("E2_COMMANDS_CHECK");
	guint i;
	for (i = 0; i < G_N_ELEMENTS (parts); i++)
		if (g_strcmp0 (wanted, parts[i].name) == 0)
			break;
	g_assert_cmpuint (i, <, G_N_ELEMENTS (parts));
	CLOSEBGL
	if (parts[i].check ())
	{
		g_print ("commands: %s passed\n", wanted);
		e2_main_closedown (TRUE, TRUE, TRUE);
		return FALSE;
	}
	OPENBGL
	return TRUE;
}
__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	deadline = g_get_monotonic_time () + 30 * G_USEC_PER_SEC;
	g_timeout_add (100, tick, NULL);
}
