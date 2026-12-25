/* Names of items are inserted into commands as they are, nothing in them is a
 * macro, a variable or something for the shell. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_command.h"
#include "e2_filestore.h"
#include "e2_option.h"
#include "e2_plugins.h"
#include "e2_utils.h"
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const gchar *names[] =
{
	"plain", "with space", " end ", "100%d", "%D0%B8%f", "%{x@y}", "a$HOME", "b${HOME}c$",
	"c`touch injected`", "d$(touch injected)", "it's", "say \"x\"", "\"quoted\"", "'quoted'",
	"back\\slash\\\\", "star*?[a]", "semi; & | < > #", "~", "-dash", "new\nline", "tab\t",
	"m\xc3\xbcll", "!bang", "$'x'", "a\\$HOME", "%$quoted$",
};

static const gchar *test_dir;
static gchar *output;
static guint failures;
static gint64 deadline;

/* Expects BGL closed, like all functions here */
static void pump (void)
{
	while (gtk_events_pending ())
		gtk_main_iteration ();
	OPENBGL
	g_usleep (5000);
	CLOSEBGL
}

static gboolean busy (ViewInfo *view)
{
	return g_atomic_int_get (&view->listcontrols.cd_working)
		|| g_atomic_int_get (&view->listcontrols.refresh_working);
}

static void wait_for_list (void)
{
	while (busy (curr_view) || busy (other_view))
		pump ();
}

static void run_action (const gchar *name)
{
	OPENBGL
	e2_action_run_simple_from (name, NULL, curr_view->treeview);
	CLOSEBGL
}

static gboolean select_name (const gchar *name)
{
	GtkTreeIter iter;
	gboolean more;
	gtk_tree_selection_unselect_all (curr_view->selection);
	for (more = gtk_tree_model_get_iter_first (curr_view->model, &iter); more;
		more = gtk_tree_model_iter_next (curr_view->model, &iter))
	{
		FileInfo *info;
		gtk_tree_model_get (curr_view->model, &iter, FINFO, &info, -1);
		if (!strcmp (info->filename, name))
		{
			GtkTreePath *path = gtk_tree_model_get_path (curr_view->model, &iter);
			gtk_tree_view_set_cursor (GTK_TREE_VIEW (curr_view->treeview), path, NULL, FALSE);
			gtk_tree_path_free (path);
			return TRUE;
		}
	}
	return FALSE;
}

static void run_command (const gchar *command)
{
	e2_command_run (command, E2_COMMAND_RANGE_DEFAULT, app.main_window
#ifdef E2_COMMANDQ
		, FALSE
#endif
	);
}

/* The arguments of the command have to be the path, or only the name */
static void expect_argument (const gchar *way, const gchar *expected)
{
	gchar *text = NULL;
	gint64 end = g_get_monotonic_time () + 2 * G_TIME_SPAN_SECOND;
	while (!g_file_get_contents (output, &text, NULL, NULL) && g_get_monotonic_time () < end)
		pump ();
	gchar *wanted = g_strconcat ("<", expected, ">", NULL);
	if (g_strcmp0 (text, wanted) != 0)
	{
		g_printerr ("%s: expected %s, got %s\n", way, wanted, (text != NULL) ? text : "nothing");
		failures++;
	}
	g_free (wanted);
	g_free (text);
	unlink (output);
}

static void expect_directory (const gchar *way, ViewInfo *view, const gchar *path)
{
	gint64 end = g_get_monotonic_time () + 2 * G_TIME_SPAN_SECOND;
	while ((busy (view) || strcmp (view->dir, path)) && g_get_monotonic_time () < end)
		pump ();
	if (strcmp (view->dir, path))
	{
		g_printerr ("%s: expected <%s>, got <%s>\n", way, path, view->dir);
		failures++;
		e2_pane_change_dir_literal ((view == curr_view) ? curr_pane : other_pane, path);
		while (busy (view) || strcmp (view->dir, path))
			pump ();
	}
}

static void check_files (const gchar *start)
{
	static const gchar *extensions[] = {".path", ".name", ".added", ".shell"};
	gchar *command = g_strdup_printf ("sh %s/capture %%p", test_dir);
	gchar *shell_command = g_strdup_printf (">sh %s/capture %%f", test_dir);
	guint i, j;
	for (i = 0; i < G_N_ELEMENTS (names); i++)
	{
		for (j = 0; j < G_N_ELEMENTS (extensions); j++)
		{
			gchar *name = g_strconcat (names[i], extensions[j], NULL);
			gchar *path = g_strconcat (start, name, NULL);
			g_assert_true (select_name (name));
			run_action ("file.open");
			expect_argument (extensions[j], path);
			/* the first command of the context menu */
			OPENBGL
			e2_action_run_simple_from ("file.open_with1", NULL, (i % 2) ? curr_view->treeview : app.main_window);
			CLOSEBGL
			expect_argument ("open with", (j == 1) ? name : path);
			if (j == 0)
			{
				run_command (command);
				expect_argument ("command", path);
				run_command (shell_command);
				expect_argument ("command in a shell", name);
				run_action ("file.view");
				expect_argument ("viewer", path);
				run_action ("file.edit");
				expect_argument ("editor", path);
			}
			g_free (path);
			g_free (name);
		}
	}
	g_free (command);
	g_free (shell_command);
}

static void check_executables (const gchar *start)
{
	guint i;
	for (i = 0; i < G_N_ELEMENTS (names); i++)
	{
		gchar *path = g_strconcat (start, names[i], NULL);
		g_assert_true (select_name (names[i]));
		run_action ("file.open");
		expect_argument ("executable", path);
		g_free (path);
	}
}

static void check_directories (const gchar *start)
{
	gchar *other = g_strdup (other_view->dir);
	guint i;
	for (i = 0; i < G_N_ELEMENTS (names); i++)
	{
		gchar *path = g_strconcat (start, names[i], "/", NULL);
		g_assert_true (select_name (names[i]));
		run_action ("file.open");
		expect_directory ("open", curr_view, path);
		run_action ("pane.go_back");
		expect_directory ("back", curr_view, start);
		run_action ("pane.go_forward");
		expect_directory ("forward", curr_view, path);
		run_action ("panes.sync");
		expect_directory ("sync", other_view, path);
		run_action ("pane.go_up");
		expect_directory ("up", curr_view, start);
		run_action ("pane.mirror");
		expect_directory ("mirror", curr_view, path);
		/* the same as at the start of a session */
		e2_pane_goto_accessible_path (curr_pane);
		wait_for_list ();
		expect_directory ("accessible", curr_view, path);
		run_action ("pane.go_up");
		expect_directory ("up", curr_view, start);
		e2_pane_change_dir_literal (other_pane, other);
		expect_directory ("other", other_view, other);
		g_assert_true (select_name (names[i]));
		run_action ("file.open_in_other");
		expect_directory ("open in other", other_view, path);
		g_assert_true (select_name (names[i]));
		run_command ("cd %f");
		expect_directory ("command", curr_view, path);
		e2_pane_change_dir_literal (curr_pane, start);
		expect_directory ("start", curr_view, start);
		g_free (path);
	}
	g_free (other);
}

/* Close all dialogs, returns FALSE if there's none */
static gboolean close_dialogs (void)
{
	GList *windows = gtk_window_list_toplevels (), *item;
	gboolean found = FALSE;
	for (item = windows; item != NULL; item = item->next)
		if (GTK_IS_DIALOG (item->data) && gtk_widget_get_visible (item->data))
		{
			gtk_dialog_response (item->data, GTK_RESPONSE_CLOSE);
			found = TRUE;
		}
	g_list_free (windows);
	return found;
}

/* Other programs which are run for getting some information */
static void check_programs (const gchar *start)
{
	E2_OptionSet *set = e2_option_get ("command-encoder");
	gchar *commands[] =
	{
		g_strdup_printf ("sh %s/capture %%p; cat %%p", test_dir),
		g_strdup_printf ("sh %s/capture", test_dir),
	};
	guint i, j;
	e2_option_bool_set ("use-external-viewer", FALSE);
	e2_option_bool_set ("use-external-encoder", TRUE);
	for (i = 0; i < G_N_ELEMENTS (names); i++)
	{
		gchar *name = g_strconcat (names[i], ".path", NULL);
		gchar *path = g_strconcat (start, name, NULL);
		gchar *type = e2_utils_get_mimetype (path);
		if (type == NULL || !g_str_has_prefix (type, "text/"))
		{
			g_printerr ("type of %s: %s\n", path, type);
			failures++;
		}
		g_free (type);
		for (j = 0; j < G_N_ELEMENTS (commands); j++)
		{
			gint64 end = g_get_monotonic_time () + 3 * G_TIME_SPAN_SECOND;
			e2_option_str_set_direct (set, commands[j]);
			g_assert_true (select_name (name));
			run_action ("file.view");
			expect_argument ((j == 0) ? "converter" : "converter without macro", path);
			while (!close_dialogs () && g_get_monotonic_time () < end)
				pump ();
			g_assert_cmpint (g_get_monotonic_time (), <, end);
		}
		g_free (path);
		g_free (name);
	}
	g_free (commands[0]);
	g_free (commands[1]);
}

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (&app.pane1.view) || busy (&app.pane2.view))
		return TRUE;
	static const struct
	{
		const gchar *name, *directory;
		void (*run) (const gchar *);
	} checks[] = {{"files", "files", check_files}, {"executables", "executables", check_executables},
		{"directories", "directories", check_directories}, {"programs", "files", check_programs}};
	const gchar *wanted = g_getenv ("E2_ITEM_NAMES_CHECK");
	guint i;
	CLOSEBGL
	test_dir = g_getenv ("E2_ITEM_NAMES_TEST");
	output = g_build_filename (test_dir, "output", NULL);
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
	{
		if (wanted != NULL && strcmp (checks[i].name, wanted))
			continue;
		gchar *start = g_strconcat (test_dir, "/", checks[i].directory, "/", NULL);
		e2_pane_change_dir_literal (curr_pane, start);
		expect_directory ("start", curr_view, start);
		checks[i].run (start);
		g_free (start);
		g_print ("%s: checked\n", checks[i].name);
	}
	if (failures == 0)
		g_print ("item name checks passed\n");
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	const gchar *create = g_getenv ("E2_ITEM_NAMES_CREATE");
	unsetenv ("LD_PRELOAD");
	if (create != NULL)
	{
		gchar **ways = g_strsplit (",.path,.name,.added,.shell", ",", -1);
		guint i, j;
		for (i = 0; i < G_N_ELEMENTS (names); i++)
			for (j = 0; ways[j] != NULL; j++)
			{
				gchar *path = g_strdup_printf ("%s/%s/%s%s", create,
					(j == 0) ? "executables" : "files", names[i], ways[j]);
				g_assert_true (g_file_set_contents (path, (j == 0) ?
					"#!/bin/sh\nexec sh \"$E2_ITEM_NAMES_TEST/capture\" \"$0\"\n" : "text\n", -1, NULL));
				if (j == 0)
				{
					chmod (path, 0755);
					g_free (path);
					path = g_strdup_printf ("%s/directories/%s", create, names[i]);
					g_assert_cmpint (mkdir (path, 0755), ==, 0);
				}
				g_free (path);
			}
		_exit (0);
	}
	g_timeout_add (500, tick, NULL);
}
