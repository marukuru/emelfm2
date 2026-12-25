/* Copying of access control lists */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_fileview.h"
#include "e2_filestore.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
#include "e2_task.h"
#include <string.h>
#include <pthread.h>
#include <unistd.h>

extern pthread_mutex_t task_mutex;

static gint64 deadline;

/* Expects BGL closed, like all functions here */
static void pump (void)
{
	while (gtk_events_pending ())
		gtk_main_iteration ();
	OPENBGL
	g_usleep (2000);
	CLOSEBGL
}

/* Stop with the text of the output pane */
static void fail (gint line, const gchar *condition, const gchar *detail)
{
	GtkTextIter start, end;
	gchar *text;
	gtk_text_buffer_get_bounds (app.tab.buffer, &start, &end);
	text = gtk_text_buffer_get_text (app.tab.buffer, &start, &end, FALSE);
	g_error ("line %d: %s, %s, output:\n%s", line, condition, detail, text);
}

static const gchar *current = "start";
#define CHECK(condition) do { if (!(condition)) fail (__LINE__, #condition, current); } while (0)
#define WAIT_FOR(condition) do { \
	deadline = g_get_monotonic_time () + 8 * G_TIME_SPAN_SECOND; \
	while (!(condition)) \
	{ \
		if (g_get_monotonic_time () > deadline) \
			fail (__LINE__, #condition, current); \
		pump (); \
	} } while (0)

static gboolean busy (ViewInfo *view)
{
	return g_atomic_int_get (&view->listcontrols.cd_working)
		|| g_atomic_int_get (&view->listcontrols.refresh_working);
}

static void configure (void)
{
	GtkTreeStore *store = GTK_TREE_STORE (e2_option_get_simple ("plugins")->ex.tree.model);
	gtk_tree_store_clear (store);
	gtk_tree_store_insert_with_values (store, NULL, NULL, -1,
		LOAD_COL, TRUE, MENU_COL, TRUE, LABEL_COL, "", ICON_COL, "", TIP_COL, "",
		FILE_COL, "e2p_acl.so", PATH_COL, g_getenv ("E2_PLUGINS_DIR"), SIG_COL, "acl", -1);
	e2_plugins_update_configured ();
}

static gboolean is_task_active (void)
{
	GList *member;
	gboolean active = FALSE;
	pthread_mutex_lock (&task_mutex);
	for (member = app.taskhistory; member != NULL; member = member->next)
	{
		E2_TaskRuntime *rt = member->data;
		if (rt != NULL && (rt->status == E2_TASK_QUEUED || rt->status == E2_TASK_RUNNING
			|| rt->status == E2_TASK_PAUSED))
			active = TRUE;
	}
	pthread_mutex_unlock (&task_mutex);
	return active;
}

/* Run an action for the items whose names begin with prefix */
static void run (const gchar *action, const gchar *prefix)
{
	GtkTreeIter iter;
	guint i, count = 0;
	current = action;
	gtk_tree_selection_unselect_all (curr_view->selection);
	for (i = 0; gtk_tree_model_iter_nth_child (curr_view->model, &iter, NULL, i); i++)
	{
		FileInfo *info;
		gtk_tree_model_get (curr_view->model, &iter, FINFO, &info, -1);
		if (g_str_has_prefix (info->filename, prefix))
		{
			gtk_tree_selection_select_iter (curr_view->selection, &iter);
			count++;
		}
	}
	CHECK (count > 0);
	OPENBGL
	e2_action_run_simple_from (action, NULL, app.main_window);
	CLOSEBGL
	WAIT_FOR (!is_task_active () && !busy (curr_view));
	pump ();
}

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (curr_view))
		return TRUE;
	CLOSEBGL
	configure ();
	run ("file.copy_acl", "old");
	run ("file.copy", "new");
	g_print ("acl actions finished\n");
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
