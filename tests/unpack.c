/* The unpack plugin: archives and their content can have any name, nothing is
 * lost when an archive is packed again, and the directories are cleaned up. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_filestore.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

static const gchar *archives[] =
{
	".tar", ".tar.gz", ".tar.bz2", ".tar.xz", ".tar.lzma", ".zip", ".7z", ".tar.7z", ".deb"
};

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
		FILE_COL, "e2p_unpack.so", PATH_COL, g_getenv ("E2_PLUGINS_DIR"), SIG_COL, "unpack", -1);
	e2_plugins_update_configured ();
}

static void change_dir (E2_PaneRuntime *rt, const gchar *path)
{
	e2_pane_change_dir_literal (rt, path);
	WAIT_FOR (!busy (&rt->view) && !strcmp (rt->view.dir, path));
}

static void select_name (const gchar *name)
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
			return;
		}
	}
	g_error ("There is no %s in %s", name, curr_view->dir);
}

static GtkWidget *find_button (GtkWidget *widget, const gchar *text)
{
	GtkWidget *button = NULL;
	if (GTK_IS_LABEL (widget) && !strcmp (gtk_label_get_text (GTK_LABEL (widget)), text))
		button = gtk_widget_get_ancestor (widget, GTK_TYPE_BUTTON);
	else if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && button == NULL; child = child->next)
			button = find_button (child->data, text);
		g_list_free (children);
	}
	return button;
}

static GtkWidget *get_button (const gchar *text)
{
	GList *windows = gtk_window_list_toplevels (), *item;
	GtkWidget *button = NULL;
	for (item = windows; item != NULL && button == NULL; item = item->next)
		if (GTK_IS_DIALOG (item->data) && gtk_widget_get_visible (item->data))
			button = find_button (item->data, text);
	g_list_free (windows);
	return button;
}

static void answer (const gchar *text)
{
	GtkWidget *button;
	WAIT_FOR ((button = get_button (text)) != NULL);
	gtk_button_clicked (GTK_BUTTON (button));
}

static gboolean has_file (const gchar *directory, const gchar *name)
{
	gchar *path = g_build_filename (directory, name, NULL);
	gboolean exists = g_file_test (path, G_FILE_TEST_EXISTS);
	g_free (path);
	return exists;
}

/* Returns the temporary directory */
static gchar *unpack (const gchar *start, const gchar *name, const gchar *member)
{
	gchar *directory;
	gint result;
	change_dir (curr_pane, start);
	select_name (name);
	OPENBGL
	result = e2_action_run_simple_from ("file.unpack", NULL, curr_view->treeview);
	CLOSEBGL
	CHECK (result);
	WAIT_FOR (!busy (curr_view) && strstr (curr_view->dir, "-unpack.tmp") != NULL);
	directory = g_strdup (curr_view->dir);
	WAIT_FOR (has_file (directory, member));
	return directory;
}

static void check_archives (const gchar *start)
{
	const gchar *prefix = g_getenv ("E2_UNPACK_NAME");
	guint i;
	for (i = 0; i < G_N_ELEMENTS (archives); i++)
	{
		gchar *name = g_strconcat (prefix, archives[i], NULL);
		gboolean package = !strcmp (archives[i], ".deb");
		gchar *directory = unpack (start, name, (package) ? "data.txt" : "file.txt");
		if (package)
		{
			/* also the item with the special name was unpacked, all from the first step is gone */
			WAIT_FOR (has_file (directory, "control.txt") && has_file (directory, prefix)
				&& !has_file (directory, "data.tar") && !has_file (directory, "control.tar"));
			g_assert_true (get_button ("Repack") == NULL);
		}
		else
		{
			gchar *added = g_build_filename (directory, "added.txt", NULL);
			g_assert_true (g_file_set_contents (added, "added\n", -1, NULL));
			g_free (added);
		}
		change_dir (curr_pane, start);
		answer ((package) ? "Delete" : "Repack");
		WAIT_FOR (!g_file_test (directory, G_FILE_TEST_EXISTS));
		g_print ("%s: done\n", archives[i]);
		g_free (directory);
		g_free (name);
	}
}

/* An archive isn't replaced if a part of it can't be packed again */
static void check_incomplete (const gchar *start)
{
	guint i;
	for (i = 0; i < 8 && geteuid () != 0; i++)
	{
		gchar *before, *after;
		gsize length_before, length_after;
		gchar *name = g_strconcat ("incomplete", archives[i], NULL);
		gchar *archive = g_build_filename (start, name, NULL);
		gchar *directory = unpack (start, name, "file.txt");
		gchar *file = g_build_filename (directory, "file.txt", NULL);
		guint count;
		g_assert_true (g_file_get_contents (archive, &before, &length_before, NULL));
		g_assert_cmpint (g_chmod (file, 0), ==, 0);
		change_dir (curr_pane, start);
		answer ("Repack");
		for (count = 0; count < 100; count++)
			pump ();
		g_assert_true (g_file_get_contents (archive, &after, &length_after, NULL));
		if (length_before != length_after || memcmp (before, after, length_before)
			|| !g_file_test (file, G_FILE_TEST_EXISTS))
			g_error ("%s was replaced though a file could not be read", name);
		g_free (before);
		g_free (after);
		g_free (file);
		g_free (directory);
		g_free (archive);
		g_free (name);
	}
}

/* The other pane becomes the active one before everything is unpacked */
static void check_other_pane (const gchar *start)
{
	gchar *name = g_strconcat (g_getenv ("E2_UNPACK_NAME"), ".deb", NULL);
	gchar *directory;
	gint result;
	E2_PaneRuntime *rt = curr_pane;
	change_dir (curr_pane, start);
	select_name (name);
	OPENBGL
	result = e2_action_run_simple_from ("file.unpack", NULL, curr_view->treeview);
	CLOSEBGL
	CHECK (result);
	e2_pane_activate_other ();
	WAIT_FOR (!busy (&rt->view) && strstr (rt->view.dir, "-unpack.tmp") != NULL);
	directory = g_strdup (rt->view.dir);
	WAIT_FOR (has_file (directory, "data.txt") && has_file (directory, "control.txt"));
	change_dir (rt, start);
	answer ("Delete");
	WAIT_FOR (!g_file_test (directory, G_FILE_TEST_EXISTS));
	e2_pane_activate_other ();
	g_free (directory);
	g_free (name);
}

/* Changes of the configuration don't matter for something that's unpacked */
static void check_configuration (const gchar *start)
{
	gchar *directory = unpack (start, "incomplete.tar", "file.txt");
	e2_plugins_unload_all (FALSE);
	configure ();
	change_dir (curr_pane, start);
	answer ("Delete");
	WAIT_FOR (!g_file_test (directory, G_FILE_TEST_EXISTS));
	g_free (directory);
}

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (&app.pane1.view) || busy (&app.pane2.view))
		return TRUE;
	static const struct
	{
		const gchar *name;
		void (*run) (const gchar *);
	} checks[] = {{"archives", check_archives}, {"incomplete", check_incomplete},
		{"other pane", check_other_pane}, {"configuration", check_configuration}};
	const gchar *wanted = g_getenv ("E2_UNPACK_CHECK");
	guint i;
	CLOSEBGL
	gchar *start = g_strdup (curr_view->dir);
	configure ();
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
	{
		if (wanted != NULL && strcmp (checks[i].name, wanted))
			continue;
		checks[i].run (start);
		g_print ("%s: checked\n", checks[i].name);
	}
	g_print ("unpack checks passed\n");
	g_free (start);
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
