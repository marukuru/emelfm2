/* Plugins can be loaded, hidden and unloaded at any time, as they are set in the
 * configuration, and whatever uses them. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
#include "e2_task.h"
#include "e2_toolbar.h"
#include <string.h>

typedef struct
{
	const gchar *file, *signature;
	gboolean load, menu;
} Row;

static gint64 deadline;

static void set_deadline (void)
{
	deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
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

static GtkTreeModel *get_rows (void)
{
	return e2_option_get_simple ("plugins")->ex.tree.model;
}

/* What's done by the dialog for the configuration of plugins */
static void configure (const Row *rows, guint count)
{
	GtkTreeStore *store = GTK_TREE_STORE (get_rows ());
	guint i;
	gtk_tree_store_clear (store);
	for (i = 0; i < count; i++)
		gtk_tree_store_insert_with_values (store, NULL, NULL, -1,
			LOAD_COL, rows[i].load, MENU_COL, rows[i].menu, LABEL_COL, "", ICON_COL, "", TIP_COL, "",
			FILE_COL, rows[i].file, PATH_COL, g_getenv ("E2_PLUGINS_DIR"), SIG_COL, rows[i].signature, -1);
	e2_plugins_update_configured ();
}

#define CONFIGURE(rows) configure (rows, G_N_ELEMENTS (rows))

static void await_message (const gchar *message)
{
	GtkTextIter start, end;
	gchar *text = g_strdup ("");
	while (strstr (text, message) == NULL)
	{
		if (g_get_monotonic_time () > deadline)
			g_error ("no '%s' in the output: %s", message, text);
		pump ();
		g_free (text);
		gtk_text_buffer_get_bounds (app.tab.buffer, &start, &end);
		text = gtk_text_buffer_get_text (app.tab.buffer, &start, &end, TRUE);
	}
	g_free (text);
	gtk_text_buffer_set_text (app.tab.buffer, "", 0);
}

static void run_action (const gchar *action, gchar *argument)
{
	OPENBGL
	e2_action_run_simple_from (action, argument, app.main_window);
	CLOSEBGL
}

/* The button for an action, in any toolbar */
static GtkWidget *find_tool (GtkWidget *widget, const gchar *action)
{
	GtkWidget *found = NULL;
	E2_ToolbarRuntime *bar = g_object_get_data (G_OBJECT (widget), "bar-runtime");
	GtkTreePath *path = g_object_get_data (G_OBJECT (widget), "bar-model-path");
	if (bar != NULL && path != NULL)
	{
		GtkTreeIter iter;
		gchar *name;
		g_assert_true (gtk_tree_model_get_iter (bar->set->ex.tree.model, &iter, path));
		gtk_tree_model_get (bar->set->ex.tree.model, &iter, 3, &name, -1);
		if (!g_strcmp0 (name, action))
			found = widget;
		g_free (name);
	}
	if (found == NULL && GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && found == NULL; child = child->next)
			found = find_tool (child->data, action);
		g_list_free (children);
	}
	return found;
}

/* Toolbar buttons and tasks in the history refer to actions */
static void check_actions (void)
{
	const Row rows[] = {
		{"e2p_du.so", "du", TRUE, TRUE},
		{"e2p_foreach.so", "foreach", TRUE, TRUE}};
	guint i;
	CONFIGURE (rows);
	e2_toolbar_recreate_all ();
	GtkWidget *button = find_tool (app.main_window, "file.du");
	g_assert_nonnull (button);
	for (i = 0; i < 2; i++)
	{
		gtk_tree_selection_select_all (curr_view->selection);
		gtk_widget_mnemonic_activate (button, FALSE);
		await_message ("total size: ");
		gtk_tree_selection_select_all (curr_view->selection);
		run_action ("file.foreach", "true %f");
		await_message ("returned '0'");
		/* as before reading the configuration again */
		e2_plugins_unload_all (FALSE);
		run_action ("history.list", NULL);
		await_message ("file.foreach");
		gtk_widget_mnemonic_activate (button, FALSE);
		await_message ("Cannot run 'file.du'");
		e2_plugins_load_configured ();
	}
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"using actions of plugins", check_actions},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| g_atomic_int_get (&curr_view->listcontrols.cd_working)
		|| g_atomic_int_get (&curr_view->listcontrols.refresh_working))
		return TRUE;
	/* part of a name, to run only the matching checks */
	const gchar *wanted = g_getenv ("E2_PLUGINS_CHECK");
	guint i;
	CLOSEBGL
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
	{
		if (wanted != NULL && strstr (checks[i].name, wanted) == NULL)
			continue;
		set_deadline ();
		checks[i].run ();
		pump ();
		g_print ("%s: passed\n", checks[i].name);
	}
	g_print ("plugin checks passed\n");
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
