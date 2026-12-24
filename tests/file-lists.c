/* State of the file lists after switching panes, sorting and refreshing. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_filestore.h"
#include "e2_plugins.h"
#include <glib/gstdio.h>
#include <string.h>

static gboolean busy (ViewInfo *view)
{
	return g_atomic_int_get (&view->listcontrols.cd_working)
		|| g_atomic_int_get (&view->listcontrols.refresh_working);
}

/* Expects BGL closed, like all functions here */
static void pump (void)
{
	while (gtk_events_pending ())
		gtk_main_iteration ();
	OPENBGL
	g_usleep (10000);
	CLOSEBGL
}

static void run_action (const gchar *name)
{
	OPENBGL
	e2_action_run_simple_from (name, NULL, app.main_window);
	CLOSEBGL
}

static void check_pane (E2_PaneRuntime *active)
{
	g_assert_true (curr_pane == active);
	g_assert_true (curr_view == &curr_pane->view);
	g_assert_true (other_view == &other_pane->view);
	g_assert_true (curr_pane != other_pane);
}

/* The panes and their views stay together if the directory of the pane which
 * becomes active has vanished, and that pane moves on to an existing one. */
static void check_switch_to_missing_directory (void)
{
	gchar *missing = g_strdup (app.pane2.view.dir);
	check_pane (&app.pane1);
	g_assert_cmpint (g_rmdir (missing), ==, 0);
	run_action ("panes.switch");
	check_pane (&app.pane2);
	gint64 deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
	while (strcmp (app.pane2.view.dir, missing) == 0 || busy (&app.pane2.view))
	{
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		pump ();
	}
	g_assert_true (g_str_has_prefix (missing, app.pane2.view.dir));
	run_action ("panes.switch");
	check_pane (&app.pane1);
	g_free (missing);
	g_print ("switching to a pane whose directory is gone: passed\n");
}

static void wait_for_refresh (ViewInfo *view)
{
	gint64 deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
	do
	{
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		pump ();
	} while (busy (view));
}

/* Space-separated names in the order of the list, without ".." */
static gchar *listed (ViewInfo *view)
{
	GtkTreeModel *model = GTK_TREE_MODEL (view->store);
	GString *names = g_string_new (NULL);
	GtkTreeIter iter;
	g_assert_true (gtk_tree_model_get_iter_first (model, &iter));
	do
	{
		FileInfo *info;
		gtk_tree_model_get (model, &iter, FINFO, &info, -1);
		if (strcmp (info->filename, "..") == 0)
			g_assert_cmpuint (names->len, ==, 0);
		else
			g_string_append_printf (names, "%s%s", (names->len > 0) ? " " : "", info->filename);
	} while (gtk_tree_model_iter_next (model, &iter));
	return g_string_free (names, FALSE);
}

static void expect_order (const gchar *expected)
{
	gchar *names = listed (&app.pane1.view);
	g_assert_cmpstr (names, ==, expected);
	g_free (names);
}

static void create (ViewInfo *view, const gchar *name)
{
	gchar *path = g_build_filename (view->dir, name, NULL);
	g_assert_true (g_file_set_contents (path, name, -1, NULL));
	g_free (path);
}

static void delete (ViewInfo *view, const gchar *name)
{
	gchar *path = g_build_filename (view->dir, name, NULL);
	g_assert_cmpint (g_unlink (path), ==, 0);
	g_free (path);
}

/* Sorting by extension groups directories by name, and lasts until some other
 * sorting is wanted, no matter how the sorting is changed. */
static void check_extension_sort (void)
{
	const gchar *ascending = "a.dir b c.dir none one.txt two.txt a.zip";
	ViewInfo *view = &app.pane1.view;
	expect_order ("a.dir b c.dir a.zip none one.txt two.txt");
	run_action ("filelist.sortext");
	expect_order (ascending);
	g_assert_true (view->extsort);

	/* the sorting survives an incremental refresh, and replacement of the store */
	create (view, "three.txt");
	run_action ("panes.refresh");
	wait_for_refresh (view);
	expect_order ("a.dir b c.dir none one.txt three.txt two.txt a.zip");
	delete (view, "three.txt");
	run_action ("panes.refresh");
	wait_for_refresh (view);
	expect_order (ascending);

	run_action ("filelist.sortext");
	expect_order ("c.dir b a.dir a.zip two.txt one.txt none");
	/* back to names, in the current direction */
	run_action ("filelist.sortname");
	g_assert_false (view->extsort);
	expect_order ("c.dir b a.dir two.txt one.txt none a.zip");
	run_action ("filelist.sortname");
	expect_order ("a.dir b c.dir a.zip none one.txt two.txt");

	/* the plugin does the same as the pane action, also from another column */
	E2P_InitData data;
	g_assert_true (e2_plugins_open_module ((gchar *) g_getenv ("E2_EXTSORT_PLUGIN"), &data));
	g_assert_nonnull (data.init (E2P_SETUP));
	run_action ("filelist.sort_by_ext");
	expect_order (ascending);
	run_action ("filelist.sortsize");
	g_assert_cmpint (view->sort_column, ==, SIZE);
	run_action ("filelist.sort_by_ext");
	g_assert_cmpint (view->sort_column, ==, FILENAME);
	expect_order (ascending);
	run_action ("filelist.sort_by_ext");
	expect_order ("c.dir b a.dir a.zip two.txt one.txt none");
	run_action ("filelist.sortname");
	run_action ("filelist.sortname");
	expect_order ("a.dir b c.dir a.zip none one.txt two.txt");
	g_print ("sorting by extension: passed\n");
}

static gboolean tick (gpointer data)
{
	if (app.main_window == NULL || curr_view == NULL || !app.pane1.view.dir[0]
		|| !app.pane2.view.dir[0] || busy (&app.pane1.view) || busy (&app.pane2.view))
		return TRUE;
	CLOSEBGL
	check_switch_to_missing_directory ();
	check_extension_sort ();
	g_print ("file list checks passed\n");
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
