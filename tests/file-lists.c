/* State of the file lists after switching panes, sorting and refreshing. */
#include "emelfm2.h"
#include "e2_action.h"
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

static gboolean tick (gpointer data)
{
	if (app.main_window == NULL || curr_view == NULL || !app.pane1.view.dir[0]
		|| !app.pane2.view.dir[0] || busy (&app.pane1.view) || busy (&app.pane2.view))
		return TRUE;
	CLOSEBGL
	check_switch_to_missing_directory ();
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
