/* The dialog which shows the images in a directory */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_fileview.h"
#include "e2_filestore.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_pane.h"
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

static const gchar *root;

static void configure (void)
{
	GtkTreeStore *store = GTK_TREE_STORE (e2_option_get_simple ("plugins")->ex.tree.model);
	gtk_tree_store_clear (store);
	gtk_tree_store_insert_with_values (store, NULL, NULL, -1,
		LOAD_COL, TRUE, MENU_COL, TRUE, LABEL_COL, "", ICON_COL, "", TIP_COL, "",
		FILE_COL, "e2p_thumbnail.so", PATH_COL, g_getenv ("E2_PLUGINS_DIR"), SIG_COL, "thumbnail", -1);
	e2_plugins_update_configured ();
}

/* Is the display's lock available for others ? */
static gpointer try_lock (gpointer data)
{
	CLOSEBGL
	OPENBGL
	g_atomic_int_set ((gint *) data, 1);
	return NULL;
}

static void check_lock (void)
{
	static gint done;
	g_atomic_int_set (&done, 0);
	g_thread_unref (g_thread_new ("lock", try_lock, &done));
	WAIT_FOR (g_atomic_int_get (&done));
}

static void run (const gchar *action, const gchar *argument)
{
	OPENBGL
	e2_action_run_simple_from (action, (gpointer) argument, app.main_window);
	CLOSEBGL
}

static void add_image (const gchar *directory, const gchar *name, gint width, gint height)
{
	gchar *path = g_build_filename (root, directory, name, NULL);
	GdkPixbuf *image = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, width, height);
	gdk_pixbuf_fill (image, 0x4080c0ff);
	CHECK (gdk_pixbuf_save (image, path, "png", NULL, NULL));
	g_object_unref (image);
	g_free (path);
}

static void go_to (const gchar *directory)
{
	gchar *path = g_strconcat (root, "/", directory, "/", NULL);
	e2_pane_change_dir (NULL, path);
	run ("panes.refresh", NULL);
	WAIT_FOR (!strcmp (curr_view->dir, path) && !busy (curr_view));
	g_free (path);
}

static GtkWidget *find_dialog (void)
{
	GList *windows = gtk_window_list_toplevels (), *window;
	GtkWidget *found = NULL;
	for (window = windows; window != NULL; window = window->next)
	{
		const gchar *title = gtk_window_get_title (window->data);
		if (title != NULL && strstr (title, "images") != NULL && gtk_widget_get_visible (window->data))
			found = window->data;
	}
	g_list_free (windows);
	return found;
}

static GtkWidget *find_icons (GtkWidget *widget)
{
	GtkWidget *found = NULL;
	if (GTK_IS_ICON_VIEW (widget))
		return widget;
	if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && found == NULL; child = child->next)
			found = find_icons (child->data);
		g_list_free (children);
	}
	return found;
}

/* The name and size of each image, and a star for those which are selected */
static gchar *get_images (GtkWidget *icons)
{
	GString *text = g_string_new ("");
	GtkTreeModel *model = gtk_icon_view_get_model (GTK_ICON_VIEW (icons));
	GtkTreeIter iter;
	gint i;
	for (i = 0; gtk_tree_model_iter_nth_child (model, &iter, NULL, i); i++)
	{
		gchar *name;
		GdkPixbuf *image;
		GtkTreePath *path = gtk_tree_path_new_from_indices (i, -1);
		gtk_tree_model_get (model, &iter, 0, &name, 1, &image, -1);
		g_string_append_printf (text, "%s%s:%dx%d%s", i ? " " : "", name, gdk_pixbuf_get_width (image),
			gdk_pixbuf_get_height (image),
			gtk_icon_view_path_is_selected (GTK_ICON_VIEW (icons), path) ? "*" : "");
		g_object_unref (image);
		g_free (name);
		gtk_tree_path_free (path);
	}
	return g_string_free (text, FALSE);
}

static void await_images (GtkWidget *icons, const gchar *expected)
{
	gchar *images = NULL;
	deadline = g_get_monotonic_time () + 8 * G_TIME_SPAN_SECOND;
	do
	{
		g_free (images);
		pump ();
		images = get_images (icons);
		if (g_get_monotonic_time () > deadline)
			g_error ("%s: images are '%s' instead of '%s'", current, images, expected);
	} while (strcmp (images, expected));
	g_free (images);
}

static GtkWidget *open_dialog (void)
{
	run ("filelist.thumbnail", NULL);
	WAIT_FOR (find_dialog () != NULL);
	return find_dialog ();
}

static void close_dialog (GtkWidget *dialog)
{
	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
	WAIT_FOR (find_dialog () == NULL);
	check_lock ();
}

static void select_image (GtkWidget *icons, gint row)
{
	GtkTreePath *path = gtk_tree_path_new_from_indices (row, -1);
	gtk_icon_view_unselect_all (GTK_ICON_VIEW (icons));
	gtk_icon_view_select_path (GTK_ICON_VIEW (icons), path);
	gtk_tree_path_free (path);
}

static void check_images (void)
{
	go_to ("some");
	GtkWidget *dialog = open_dialog ();
	GtkWidget *icons = find_icons (dialog);
	/* neither the text nor the link to a pipe */
	await_images (icons, "big.png:128x64 link.png:20x30 small.png:20x30");
	close_dialog (dialog);
	/* now those which were saved */
	dialog = open_dialog ();
	await_images (find_icons (dialog), "big.png:128x64 link.png:20x30 small.png:20x30");
	close_dialog (dialog);

	e2_option_set_from_string ("thumb-limit", "50");
	dialog = open_dialog ();
	await_images (find_icons (dialog), "big.png:50x25 link.png:20x30 small.png:20x30");
	close_dialog (dialog);
	e2_option_set_from_string ("thumb-limit", "128");
	/* images of that size aren't expected in the cache */
	dialog = open_dialog ();
	await_images (find_icons (dialog), "big.png:128x64 link.png:20x30 small.png:20x30");
	e2_option_set_from_string ("thumb-scale", "false");
	run ("panes.refresh", NULL);
	await_images (find_icons (dialog), "big.png:400x200 link.png:20x30 small.png:20x30");
	close_dialog (dialog);
	e2_option_set_from_string ("thumb-scale", "true");
}

/* The images can be shown though they can't be saved */
static void check_unsaved (void)
{
	gchar *cache = g_build_filename (g_get_home_dir (), ".cache", "thumbnails", NULL);
	gchar *moved = g_strconcat (cache, ".moved", NULL);
	g_rename (cache, moved);
	CHECK (g_file_set_contents (cache, "", 0, NULL));
	go_to ("other");
	GtkWidget *dialog = open_dialog ();
	await_images (find_icons (dialog), "other.png:128x128");
	close_dialog (dialog);
	g_unlink (cache);
	g_rename (moved, cache);
	g_free (moved);
	g_free (cache);
}

static void check_changes (void)
{
	go_to ("some");
	GtkWidget *dialog = open_dialog ();
	GtkWidget *icons = find_icons (dialog);
	await_images (icons, "big.png:128x64 link.png:20x30 small.png:20x30");
	select_image (icons, 1);
	pump ();
	CHECK (gtk_tree_selection_count_selected_rows (curr_view->selection) == 1);
	add_image ("some", "added.png", 10, 10);
	run ("panes.refresh", NULL);
	await_images (icons, "added.png:10x10 big.png:128x64 link.png:20x30* small.png:20x30");
	CHECK (gtk_tree_selection_count_selected_rows (curr_view->selection) == 1);
	go_to ("empty");
	await_images (icons, "");
	go_to ("other");
	await_images (icons, "other.png:128x128");
	gchar *path = g_build_filename (root, "some", "added.png", NULL);
	CHECK (g_unlink (path) == 0);
	g_free (path);
	select_image (icons, 0);
	CHECK (gtk_tree_selection_count_selected_rows (curr_view->selection) == 1);
	close_dialog (dialog);
	CHECK (gtk_tree_selection_count_selected_rows (curr_view->selection) == 1);
}

static void count_released (gpointer count, GObject *object)
{
	(*(gint *) count)++;
}

static void activate_item (GtkWidget *icons, const gchar *label)
{
	GList *windows, *window, *children, *child;
	gboolean handled, found = FALSE;
	g_signal_emit_by_name (icons, "popup-menu", &handled);
	pump ();
	windows = gtk_window_list_toplevels ();
	for (window = windows; window != NULL && !found; window = window->next)
	{
		GtkWidget *menu = gtk_bin_get_child (GTK_BIN (window->data));
		if (menu == NULL || !GTK_IS_MENU (menu) || !gtk_widget_get_mapped (menu))
			continue;
		children = gtk_container_get_children (GTK_CONTAINER (menu));
		for (child = children; child != NULL && !found; child = child->next)
			if (!g_strcmp0 (gtk_menu_item_get_label (child->data), label))
			{
				found = TRUE;
				gtk_menu_shell_activate_item (GTK_MENU_SHELL (menu), child->data, TRUE);
			}
		g_list_free (children);
	}
	g_list_free (windows);
	CHECK (found);
	pump ();
}

/* All images are released sometime */
static void check_release (void)
{
	const gchar *labels[] = {"Rotate _+", "Rotate _-", "_Flip"};
	gint released = 0;
	guint i;
	go_to ("some");
	GtkWidget *dialog = open_dialog ();
	GtkWidget *icons = find_icons (dialog);
	await_images (icons, "big.png:128x64 link.png:20x30 small.png:20x30");
	for (i = 0; i <= G_N_ELEMENTS (labels); i++)
	{
		GtkTreeModel *model = gtk_icon_view_get_model (GTK_ICON_VIEW (icons));
		GtkTreeIter iter;
		GdkPixbuf *image;
		gtk_tree_model_get_iter_first (model, &iter);
		gtk_tree_model_get (model, &iter, 1, &image, -1);
		g_object_weak_ref (G_OBJECT (image), count_released, &released);
		g_object_unref (image);
		if (i < G_N_ELEMENTS (labels))
		{
			select_image (icons, 0);
			activate_item (icons, labels[i]);
			await_images (icons, i ? "big.png:128x64* link.png:20x30 small.png:20x30"
				: "big.png:64x128* link.png:20x30 small.png:20x30");
		}
		else
		{
			run ("panes.refresh", NULL);
			WAIT_FOR (released == i + 1);
		}
		CHECK (released == i + 1);
	}
	close_dialog (dialog);
}

/* The dialog and the plugin may vanish while images are loaded */
static void check_closing (void)
{
	guint i;
	go_to ("many");
	for (i = 0; i < 6; i++)
	{
		gint64 start = g_get_monotonic_time ();
		GtkWidget *dialog = open_dialog ();
		OPENBGL
		g_usleep (i * 10000);
		CLOSEBGL
		if (i % 2)
		{
			e2_plugins_unload_all (FALSE);
			CHECK (find_dialog () == NULL);
			e2_plugins_load_configured ();
		}
		else
			close_dialog (dialog);
		CHECK (g_get_monotonic_time () - start < 4 * G_TIME_SPAN_SECOND);
	}
	/* another directory is shown without delay */
	GtkWidget *dialog = open_dialog ();
	pump ();
	go_to ("other");
	await_images (find_icons (dialog), "other.png:128x128");
	close_dialog (dialog);
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"images", check_images},
	{"unsaved", check_unsaved},
	{"changes", check_changes},
	{"release", check_release},
	{"closing", check_closing},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (curr_view))
		return TRUE;
	/* part of a name, to run only the matching checks */
	const gchar *wanted = g_getenv ("E2_THUMBNAILS_CHECK");
	guint i;
	CLOSEBGL
	root = g_getenv ("E2_THUMBNAILS_TEST");
	configure ();
	add_image ("some", "big.png", 400, 200);
	add_image ("some", "small.png", 20, 30);
	add_image ("other", "other.png", 300, 300);
	for (i = 0; i < 12; i++)
	{
		gchar *name = g_strdup_printf ("%02u.png", i);
		add_image ("many", name, 1500, 1500);
		g_free (name);
	}
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
	{
		if (wanted != NULL && strstr (checks[i].name, wanted) == NULL)
			continue;
		current = checks[i].name;
		checks[i].run ();
		g_print ("%s: passed\n", current);
	}
	g_print ("thumbnails checks passed\n");
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
