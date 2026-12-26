/* The pack plugin: the items which were selected at the start are packed, their
 * names and the name of the archive can be anything. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_command.h"
#include "e2_filestore.h"
#include "e2_dialog.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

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

static void set_deadline (void)
{
	deadline = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;
}

/* Stop with the text of the output pane */
static void fail (gint line, const gchar *condition)
{
	GtkTextIter start, end;
	gchar *text;
	gtk_text_buffer_get_bounds (app.tab.buffer, &start, &end);
	text = gtk_text_buffer_get_text (app.tab.buffer, &start, &end, FALSE);
	g_error ("line %d: %s, directories %s and %s, output:\n%s", line, condition,
		curr_view->dir, other_view->dir, text);
}

#define CHECK(condition) do { if (!(condition)) fail (__LINE__, #condition); } while (0)
#define WAIT_FOR(condition) do { set_deadline (); while (!(condition)) \
	{ if (g_get_monotonic_time () > deadline) fail (__LINE__, #condition); pump (); } } while (0)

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
		FILE_COL, "e2p_pack.so", PATH_COL, g_getenv ("E2_PLUGINS_DIR"), SIG_COL, "pack", -1);
	e2_plugins_update_configured ();
}

static void change_dir (E2_PaneRuntime *rt, const gchar *path)
{
	e2_pane_change_dir_literal (rt, path);
	WAIT_FOR (!busy (&rt->view) && !strcmp (rt->view.dir, path));
}

static void select_all (void)
{
	gtk_tree_selection_select_all (curr_view->selection);
}

/* The only visible dialog */
static GtkWidget *get_dialog (void)
{
	GList *windows = gtk_window_list_toplevels (), *item;
	GtkWidget *dialog = NULL;
	for (item = windows; item != NULL && dialog == NULL; item = item->next)
		if (GTK_IS_DIALOG (item->data) && gtk_widget_get_visible (item->data))
			dialog = item->data;
	g_list_free (windows);
	return dialog;
}

static void find_input (GtkWidget *widget, GtkWidget **found)
{
	if (GTK_IS_COMBO_BOX (widget))
		found[1] = widget;
	else if (GTK_IS_ENTRY (widget))
		found[0] = widget;
	else if (GTK_IS_CONTAINER (widget))
		gtk_container_foreach (GTK_CONTAINER (widget), (GtkCallback) find_input, found);
}

static guint questions;

/* Answer the question about an existing file, which is waited for */
static gboolean refuse (gpointer unused)
{
	CLOSEBGL
	GtkWidget *dialog = get_dialog ();
	if (dialog != NULL)
	{
		questions++;
		gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CANCEL);
		gtk_widget_hide (dialog);
	}
	OPENBGL
	return TRUE;
}

static void pack (const gchar *start, const gchar *other, const gchar *name, gint type,
	const gchar *result)
{
	GtkWidget *dialog, *found[2] = { NULL, NULL };
	change_dir (curr_pane, start);
	select_all ();
	OPENBGL
	gboolean started = e2_action_run_simple_from ("file.pack", NULL, curr_view->treeview);
	CLOSEBGL
	CHECK (started);
	WAIT_FOR ((dialog = get_dialog ()) != NULL);
	find_input (dialog, found);
	CHECK (found[0] != NULL && found[1] != NULL);
	gtk_entry_set_text (GTK_ENTRY (found[0]), name);
	gtk_combo_box_set_active (GTK_COMBO_BOX (found[1]), type);
	/* this doesn't matter anymore */
	change_dir (curr_pane, other);
	select_all ();
	questions = 0;
	guint timer = g_timeout_add (50, refuse, NULL);
	gtk_dialog_response (GTK_DIALOG (dialog), E2_RESPONSE_APPLY);
	g_source_remove (timer);
	g_assert_cmpuint (questions, ==, (result == NULL) ? 1 : 0);
	if (result == NULL)
	{
		CHECK (e2_command_count_running_tasks (TRUE, TRUE) == 0);
		return;
	}
	CHECK (get_dialog () == NULL);
	WAIT_FOR (g_file_test (result, G_FILE_TEST_EXISTS)
		&& e2_command_count_running_tasks (TRUE, TRUE) == 0);
}

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (&app.pane1.view) || busy (&app.pane2.view))
		return TRUE;
	static const gchar *extensions[] = { ".tar.gz", ".tar.bz2", ".tar.lzma", ".tar.xz",
		".tar", ".zip", ".7z" };
	guint i;
	CLOSEBGL
	gchar *start = g_strdup (curr_view->dir), *other = g_strdup (other_view->dir);
	configure ();
	for (i = 0; i < G_N_ELEMENTS (extensions); i++)
	{
		/* not into the source, which is packed once more */
		gchar *name = g_strconcat (g_getenv ("E2_PACK_TEST"), "/out/100%d $HOME", NULL);
		gchar *result = g_strconcat (name, extensions[i], NULL);
		pack (start, other, name, i, result);
		if (i == 0)
			pack (start, other, name, i, NULL);
		g_free (name);
		g_free (result);
	}
	gchar *result = g_strconcat (start, "-relative.tar", NULL);
	pack (start, other, "-relative", 4, result);
	g_free (result);
	g_print ("pack checks passed\n");
	g_free (start);
	g_free (other);
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
