/* Exercise tabs through real GTK signals after asynchronous directory loading. */
#include "emelfm2.h"
#include "e2_option.h"
#include "e2_tabs.h"
#include "e2_pane.h"
#include "e2_action.h"
#include "e2_terminal.h"
#include <signal.h>
#include <gdk/gdkkeysyms.h>
#include <glib/gstdio.h>
#ifdef USE_GTK3_0
#include <dlfcn.h>
#endif

static GtkWidget *book, *output, *commandbar;
static guint step, first_history_length;
#ifdef USE_GTK3_0
/* Model a rebuild between GTK frames: the event queue may be empty even
 * though layout is still pending. Do not let incidental events allocate the
 * replacement panes during the disable/re-enable-tabs regression. */
gboolean g_main_context_pending (GMainContext *context)
{
	if (step == 7 && app.window.rebuilding) return FALSE;
	gboolean (*pending) (GMainContext *) = dlsym (RTLD_NEXT, "g_main_context_pending");
	return pending (context);
}
#endif
static const gchar *root;
static const gchar *long_left = "left-folder-with-a-very-long-name-and-distinct-ending";
static const gchar *long_right = "right-folder-with-a-very-long-name-and-another-ending";
static const gchar *long_unicode = "日本語-長いフォルダー名と中央の文字列-終わり";
static gboolean idle (void)
{
	return app.pane1.view.dir[0] && app.pane2.view.dir[0]
		&& !app.pane1.view.listcontrols.newpath && !app.pane2.view.listcontrols.newpath
		&& !g_atomic_int_get (&app.pane1.view.listcontrols.cd_working)
		&& !g_atomic_int_get (&app.pane2.view.listcontrols.cd_working)
		&& !g_atomic_int_get (&app.pane1.view.listcontrols.refresh_working)
		&& !g_atomic_int_get (&app.pane2.view.listcontrols.refresh_working)
		&& gtk_widget_get_sensitive (app.window.panes_outer_box);
}
static void path_is (E2_PaneRuntime *pane, const gchar *name)
{
	gchar *path = g_strconcat (root, "/", name, "/", NULL);
	g_assert_cmpstr (pane->view.dir, ==, path);
	g_free (path);
}
static void cd (E2_PaneRuntime *pane, const gchar *name)
{
	gchar *path = g_build_filename (root, name, NULL);
	e2_pane_change_dir (pane, path);
	g_free (path);
}
static void control_key (guint key)
{
	GdkEventKey event = {0};
	event.type = GDK_KEY_PRESS;
	event.keyval = key;
	event.state = GDK_CONTROL_MASK;
	event.window = gtk_widget_get_window (app.main_window);
	gboolean handled = FALSE;
	g_signal_emit_by_name (app.main_window, "key-press-event", &event, &handled);
	g_assert_true (handled);
}
static void new_tab (void)
{
	control_key (GDK_n);
}
static void new_tab_button (void)
{
#if GTK_CHECK_VERSION(2,20,0)
	GtkWidget *button = gtk_notebook_get_action_widget (GTK_NOTEBOOK (book), GTK_PACK_END);
	g_assert_true (GTK_IS_BUTTON (button));
	g_assert_true (gtk_widget_get_mapped (button));
	gtk_button_clicked (GTK_BUTTON (button));
#else
	new_tab ();
#endif
}
static void next_tab (void)
{
	control_key (GDK_Tab);
}
static void focus_name (ViewInfo *view, const gchar *name)
{
	GtkTreeIter iter;
	g_assert_true (e2_tree_find_iter_from_str (view->model, FILENAME, name, &iter, FALSE));
	GtkTreePath *path = gtk_tree_model_get_path (view->model, &iter);
	gtk_tree_view_set_cursor (GTK_TREE_VIEW (view->treeview), path, NULL, FALSE);
	gtk_tree_path_free (path);
}
static void cursor_is (ViewInfo *view, const gchar *name)
{
	GtkTreePath *path;
	GtkTreeIter iter;
	gtk_tree_view_get_cursor (GTK_TREE_VIEW (view->treeview), &path, NULL);
	g_assert_nonnull (path);
	g_assert_true (gtk_tree_model_get_iter (view->model, &iter, path));
	gchar *actual;
	gtk_tree_model_get (view->model, &iter, FILENAME, &actual, -1);
	g_assert_cmpstr (actual, ==, name);
	g_free (actual);
	gtk_tree_path_free (path);
}
static gboolean page_is (gint number, gint count)
{
	return gtk_notebook_get_n_pages (GTK_NOTEBOOK (book)) == count
		&& gtk_notebook_get_current_page (GTK_NOTEBOOK (book)) == number && idle ();
}
static void structure (void)
{
	if (!gtk_widget_get_mapped (app.pane1.view.treeview)
		|| !gtk_widget_get_mapped (app.pane2.view.treeview))
	{
		gint position, maximum;
		g_object_get (app.window.panes_paned, "position", &position,
			"max-position", &maximum, NULL);
		g_printerr ("pane-tabs: step %u, divider %d/%d, ratio %f\n",
			step, position, maximum, app.window.panes_paned_ratio);
	}
	GtkWidget *page = gtk_notebook_get_nth_page (GTK_NOTEBOOK (book),
		gtk_notebook_get_current_page (GTK_NOTEBOOK (book)));
	g_assert_true (gtk_widget_get_child_visible (page));
	g_assert_true (gtk_widget_get_mapped (app.pane1.view.treeview));
	g_assert_true (gtk_widget_get_mapped (app.pane2.view.treeview));
	g_assert_true (gtk_widget_is_ancestor (app.pane1.outer_box, page));
	g_assert_true (gtk_widget_is_ancestor (app.pane2.outer_box, page));
	g_assert_true (gtk_widget_is_ancestor (app.pane1.toolbar.toolbar_container, page));
	g_assert_true (gtk_widget_is_ancestor (app.pane2.toolbar.toolbar_container, page));
	g_assert_false (gtk_widget_is_ancestor (app.commandbar.toolbar_container, book));
	g_assert_false (gtk_widget_is_ancestor (app.outbook, book));
	g_assert_true (gtk_paned_get_child2 (GTK_PANED (app.window.output_paned)) == output);
}
static GtkWidget *title (gint index)
{
	GtkWidget *page = gtk_notebook_get_nth_page (GTK_NOTEBOOK (book), index);
	GtkWidget *box = gtk_notebook_get_tab_label (GTK_NOTEBOOK (book), page);
	GList *children = gtk_container_get_children (GTK_CONTAINER (box));
	GtkWidget *title = children->data;
	g_list_free (children);
	return title;
}
static void label_is (gint index, const gchar *left, const gchar *right)
{
	GList *children = gtk_container_get_children (GTK_CONTAINER (title (index)));
	g_assert_cmpuint (g_list_length (children), ==, 3);
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (children->data)), ==, left);
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (children->next->data)), ==, " | ");
	g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (children->next->next->data)), ==, right);
	g_list_free (children);
}
static void shortening_is (gint index, gboolean left, gboolean right)
{
	GList *children = gtk_container_get_children (GTK_CONTAINER (title (index)));
	gboolean expected[] = { left, FALSE, right };
	for (guint i = 0; i < 3; i++)
	{
		GtkLabel *label = GTK_LABEL (g_list_nth_data (children, i));
		PangoLayout *layout = gtk_label_get_layout (label);
		if (pango_layout_is_ellipsized (layout) != expected[i])
			g_error ("tab title at step %u: '%s' unexpectedly %s at width %d", step,
				gtk_label_get_text (label), expected[i] ? "unshortened" : "shortened",
				pango_layout_get_width (layout) / PANGO_SCALE);
		if (!expected[i]) continue;
		/* Check actual shaped runs: the ellipsis must leave text at both ends,
		 * including for multibyte names, rather than hide an entire folder. */
		PangoLayoutLine *line = pango_layout_get_line_readonly (layout, 0);
		guint ellipses = 0;
		for (GSList *link = line->runs; link != NULL; link = link->next)
		{
			PangoItem *item = ((PangoGlyphItem *) link->data)->item;
			if (item->analysis.flags & PANGO_ANALYSIS_FLAG_IS_ELLIPSIS)
			{
				ellipses++;
				g_assert_cmpint (item->offset, >, 0);
				g_assert_cmpint (item->offset + item->length, <,
					strlen (gtk_label_get_text (label)));
			}
		}
		g_assert_cmpuint (ellipses, ==, 1);
	}
	g_list_free (children);
	gchar *tip = gtk_widget_get_tooltip_text (title (index));
	gchar *expected_tip = g_strdup_printf ("%s\n%s", app.pane1.view.dir, app.pane2.view.dir);
	g_assert_cmpstr (tip, ==, expected_tip);
	g_free (expected_tip);
	g_free (tip);
}
static void close_tab (gint index)
{
	GtkWidget *page = gtk_notebook_get_nth_page (GTK_NOTEBOOK (book), index);
	GtkWidget *box = gtk_notebook_get_tab_label (GTK_NOTEBOOK (book), page);
	GList *children = gtk_container_get_children (GTK_CONTAINER (box));
    GtkWidget *button = NULL;
    for (GList *link = children; link != NULL; link = link->next)
        if (GTK_IS_BUTTON (link->data)) { button = link->data; break; }
    g_assert_nonnull (button);
    gtk_button_clicked (GTK_BUTTON (button));
	g_list_free (children);
}
static gboolean tick (gpointer data)
{
	if (app.main_window == NULL || curr_view == NULL || !idle ()) return TRUE;
	/* GTK 3 allocates the updated labels on the next frame, after directory
	 * workers finish. Inspect the rendered layouts only once paths settle,
	 * and once the titles have got their size after a tab was added or chosen. */
	static gchar *painted_left, *painted_right;
	static gint painted_page = -1, painted_pages = -1;
	gint page = (book == NULL) ? -1 : gtk_notebook_get_current_page (GTK_NOTEBOOK (book));
	gint pages = (book == NULL) ? -1 : gtk_notebook_get_n_pages (GTK_NOTEBOOK (book));
	if (g_strcmp0 (painted_left, app.pane1.view.dir) != 0
		|| g_strcmp0 (painted_right, app.pane2.view.dir) != 0
		|| painted_page != page || painted_pages != pages)
	{
		painted_page = page;
		painted_pages = pages;
		g_free (painted_left); g_free (painted_right);
		painted_left = g_strdup (app.pane1.view.dir);
		painted_right = g_strdup (app.pane2.view.dir);
		return TRUE;
	}
	CLOSEBGL
	switch (step)
	{
		case 0:
			root = g_getenv ("E2_TABS_TEST");
			book = gtk_paned_get_child1 (GTK_PANED (app.window.output_paned));
			g_assert_true (GTK_IS_NOTEBOOK (book));
			output = gtk_paned_get_child2 (GTK_PANED (app.window.output_paned));
			commandbar = app.commandbar.toolbar_container;
			g_assert_true (page_is (0, 1));
			structure ();
			path_is (&app.pane1, "alpha"); path_is (&app.pane2, "beta");
			label_is (0, "alpha", "beta");
			shortening_is (0, FALSE, FALSE);
			focus_name (&app.pane1.view, "two");
			GtkTreeIter selected;
			g_assert_true (e2_tree_find_iter_from_str (app.pane1.view.model,
				FILENAME, "one", &selected, FALSE));
			gtk_tree_selection_select_iter (app.pane1.view.selection, &selected);
			g_assert_cmpint (gtk_tree_selection_count_selected_rows (app.pane1.view.selection), ==, 2);
			focus_name (&app.pane2.view, "one");
			gtk_tree_selection_unselect_all (app.pane2.view.selection);
			first_history_length = g_list_length (app.pane1.opendirs);
#ifdef E2_VTE
			if (g_getenv ("E2_TABS_VTE") != NULL)
			{
				gchar *shell = g_build_filename (root, "shell", NULL);
				e2_option_str_set_direct (e2_option_get ("terminal-shell"), shell);
				g_free (shell);
				OPENBGL
				e2_action_run_simple_from ("terminal.open_here", NULL, app.main_window);
				CLOSEBGL
				g_assert_true (e2_terminal_has_focus ());
			}
#endif
			new_tab ();
			break;
		case 1:
			if (!page_is (1, 2)) goto wait;
			structure ();
			g_assert_true (app.commandbar.toolbar_container == commandbar);
			path_is (&app.pane1, "alpha"); path_is (&app.pane2, "beta");
			cd (&app.pane1, "gamma"); cd (&app.pane2, "delta");
			/* Start workers and rebuild while they need GTK to finish. */
			OPENBGL
			e2_fileview_cd_manage (&app.pane1.view.listcontrols);
			CLOSEBGL
			e2_window_recreate (&app.window);
			commandbar = app.commandbar.toolbar_container;
			/* The requested tab must retain its original pair of directories. */
			gtk_notebook_set_current_page (GTK_NOTEBOOK (book), 0);
			break;
		case 2:
			if (!page_is (0, 2)) goto wait;
			path_is (&app.pane1, "alpha"); path_is (&app.pane2, "beta");
			cursor_is (&app.pane1.view, "two");
			cursor_is (&app.pane2.view, "one");
			g_assert_true (gtk_window_get_focus (GTK_WINDOW (app.main_window)) == curr_view->treeview);
			g_assert_cmpint (gtk_tree_selection_count_selected_rows (app.pane1.view.selection), ==, 2);
			g_assert_cmpint (gtk_tree_selection_count_selected_rows (app.pane2.view.selection), ==, 0);
			label_is (1, "gamma", "delta");
			g_assert_cmpuint (g_list_length (app.pane1.opendirs), ==, first_history_length);
			gtk_notebook_set_current_page (GTK_NOTEBOOK (book), 1);
			break;
		case 3:
			if (!page_is (1, 2)) goto wait;
			path_is (&app.pane1, "gamma"); path_is (&app.pane2, "delta");
			structure ();
			g_assert_true (app.commandbar.toolbar_container == commandbar);
			g_assert_cmpuint (g_list_length (app.pane1.opendirs), ==, first_history_length + 1);
			app.pane1.view.show_hidden = TRUE;
			e2_fileview_refilter_list (&app.pane1.view);
			e2_fileview_sort_column (SIZE, &app.pane1.view);
			focus_name (&app.pane1.view, "one");
			focus_name (&app.pane2.view, "two");
			gtk_notebook_set_current_page (GTK_NOTEBOOK (book), 0);
			break;
		case 4:
			if (!page_is (0, 2)) goto wait;
			g_assert_false (app.pane1.view.show_hidden);
			g_assert_cmpint (app.pane1.view.sort_column, ==, FILENAME);
			gtk_notebook_set_current_page (GTK_NOTEBOOK (book), 1);
			break;
		case 5:
			if (!page_is (1, 2)) goto wait;
			g_assert_true (app.pane1.view.show_hidden);
			g_assert_cmpint (app.pane1.view.sort_column, ==, SIZE);
			cursor_is (&app.pane1.view, "one");
			cursor_is (&app.pane2.view, "two");
			e2_option_bool_set ("panes-horizontal", TRUE);
			e2_window_recreate (&app.window);
			g_assert_true (page_is (1, 2));
			structure ();
			close_tab (0);
			g_assert_true (page_is (0, 1));
			new_tab (); new_tab (); new_tab ();
			break;
		case 6:
			if (!page_is (3, 4)) goto wait;
			path_is (&app.pane1, "gamma"); path_is (&app.pane2, "delta");
			close_tab (3);
			break;
		case 7:
			if (!page_is (2, 3)) goto wait;
			e2_option_bool_set ("pane-tabs", FALSE);
			e2_window_recreate (&app.window);
			g_assert_false (GTK_IS_NOTEBOOK (gtk_paned_get_child1 (GTK_PANED (app.window.output_paned))));
			path_is (&app.pane1, "gamma");
			e2_option_bool_set ("pane-tabs", TRUE);
			e2_window_recreate (&app.window);
			book = gtk_paned_get_child1 (GTK_PANED (app.window.output_paned));
			g_assert_cmpint (gtk_notebook_get_n_pages (GTK_NOTEBOOK (book)), ==, 1);
			structure ();
			new_tab_button ();
			break;
		case 8:
			if (!page_is (1, 2)) goto wait;
			structure ();
			path_is (&app.pane1, "gamma"); path_is (&app.pane2, "delta");
			gchar *literal = g_strconcat (root, "/$HOME %f 日本語/", NULL);
			e2_pane_restore_dir (&app.pane1, literal);
			g_free (literal);
			/* Also rebuild with a directory request queued but not dispatched. */
			e2_window_recreate (&app.window);
			gtk_notebook_set_current_page (GTK_NOTEBOOK (book), 0);
			break;
		case 9:
			if (!page_is (0, 2)) goto wait;
			path_is (&app.pane1, "gamma");
			label_is (1, "$HOME %f 日本語", "delta");
			gtk_notebook_set_current_page (GTK_NOTEBOOK (book), 1);
			break;
		case 10:
			if (!page_is (1, 2)) goto wait;
			path_is (&app.pane1, "$HOME %f 日本語");
			focus_name (&app.pane2.view, "two");
			if (curr_pane != &app.pane2) e2_pane_activate_other ();
			gtk_widget_grab_focus (app.pane2.view.treeview);
			next_tab ();
			break;
		case 11:
			if (!page_is (0, 2)) goto wait;
			path_is (&app.pane1, "gamma");
			g_assert_true (curr_pane == &app.pane1);
			next_tab ();
			break;
		case 12:
			if (!page_is (1, 2)) goto wait;
			path_is (&app.pane1, "$HOME %f 日本語");
			cursor_is (&app.pane2.view, "two");
			g_assert_true (curr_pane == &app.pane2);
			g_assert_true (gtk_window_get_focus (GTK_WINDOW (app.main_window)) == app.pane2.view.treeview);
			new_tab_button ();
			break;
		case 13:
			if (!page_is (2, 3)) goto wait;
			next_tab ();
			break;
		case 14:
			if (!page_is (0, 3)) goto wait;
			/* Both presses arrive before the deferred switch is processed. */
			next_tab (); next_tab ();
			break;
		case 15:
			if (!page_is (2, 3)) goto wait;
			close_tab (1); close_tab (0);
			next_tab ();
			break;
		case 16:
			if (!page_is (0, 1)) goto wait;
			cursor_is (&app.pane2.view, "two");
			structure ();
#ifdef E2_VTE
			if (g_getenv ("E2_TABS_VTE") != NULL)
			{
				gchar *marker = g_build_filename (root, "alpha", "terminal-started", NULL);
				gchar *pid;
				g_assert_true (g_file_get_contents (marker, &pid, NULL, NULL));
				g_assert_cmpint (kill (atoi (pid), 0), ==, 0);
				g_free (marker); g_free (pid);
			}
#endif
			cd (&app.pane1, long_left); cd (&app.pane2, long_right);
			break;
		case 17:
			label_is (0, long_left, long_right);
			shortening_is (0, TRUE, TRUE);
			new_tab ();
			break;
		case 18:
			if (!page_is (1, 2)) goto wait;
			label_is (1, long_left, long_right);
			shortening_is (1, TRUE, TRUE);
			cd (&app.pane1, "alpha");
			break;
		case 19:
			label_is (1, "alpha", long_right);
			shortening_is (1, FALSE, TRUE);
			cd (&app.pane1, long_unicode); cd (&app.pane2, "beta");
			break;
		case 20:
			label_is (1, long_unicode, "beta");
			shortening_is (1, TRUE, FALSE);
			e2_pane_restore_dir (&app.pane2, "/");
			break;
		case 21:
			label_is (1, long_unicode, "/");
			shortening_is (1, TRUE, FALSE);
			gtk_notebook_set_current_page (GTK_NOTEBOOK (book), 0);
			break;
		case 22:
			if (!page_is (0, 2)) goto wait;
			label_is (0, long_left, long_right);
			shortening_is (0, TRUE, TRUE);
			new_tab ();
			break;
		case 23:
			if (!page_is (2, 3)) goto wait;
			/* Close the current tab, and the one which would be shown instead */
			close_tab (2); close_tab (1);
			break;
		case 24:
			if (!page_is (0, 1)) goto wait;
			structure ();
			new_tab ();
			break;
		case 25:
			if (!page_is (1, 2)) goto wait;
			/* This mustn't return to the closed tab */
			close_tab (1); next_tab ();
			break;
		case 26:
			if (!page_is (0, 1)) goto wait;
			new_tab ();
			break;
		case 27:
			if (!page_is (1, 2)) goto wait;
			/* The last tab stays open, also when others follow later */
			close_tab (1); close_tab (0);
			g_assert_true (page_is (0, 1));
			new_tab ();
			break;
		case 28:
			if (!page_is (1, 2)) goto wait;
			structure ();
			close_tab (1);
			gchar *done = g_build_filename (root, "passed", NULL);
			g_file_set_contents (done, "passed", -1, NULL);
			g_free (done);
			g_free (painted_left); g_free (painted_right);
			e2_main_closedown (TRUE, TRUE, TRUE);
			return FALSE;
	}
	fprintf (stderr, "pane-tabs: step %u passed\n", step++);
wait:
	OPENBGL
	return TRUE;
}
static gboolean timed_out (gpointer data)
{
	g_error ("tab test timed out at step %u: cd %d/%d refresh %d/%d paths %s | %s",
		step, app.pane1.view.listcontrols.cd_working, app.pane2.view.listcontrols.cd_working,
		app.pane1.view.listcontrols.refresh_working, app.pane2.view.listcontrols.refresh_working,
		app.pane1.view.dir, app.pane2.view.dir);
	return FALSE;
}
__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (100, tick, NULL);
	g_timeout_add_seconds (15, timed_out, NULL);
}
