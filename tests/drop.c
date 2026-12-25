/* Items which are dragged into a file pane */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_dnd.h"
#include "e2_fileview.h"
#include "e2_filestore.h"
#include "e2_task.h"
#include <string.h>

extern gboolean btn2_released;

/* The program uses these instead of the ones in the library, so no real drag is needed */
static GdkDragAction offered = GDK_ACTION_COPY;
static gchar **dropped;
static guint finished;
static gboolean succeeded, deleting;

GdkDragAction gdk_drag_context_get_actions (GdkDragContext *context)
{
	return offered;
}

GdkDragAction gdk_drag_context_get_suggested_action (GdkDragContext *context)
{
	return offered;
}

GtkWidget *gtk_drag_get_source_widget (GdkDragContext *context)
{
	return NULL;
}

#if GTK_CHECK_VERSION(3,0,0)
GdkDevice *gdk_drag_context_get_device (GdkDragContext *context)
{
	return NULL;
}
#endif

void gdk_drag_status (GdkDragContext *context, GdkDragAction action, guint32 time)
{
}

void gtk_drag_finish (GdkDragContext *context, gboolean success, gboolean del, guint32 time)
{
	finished++;
	succeeded = success;
	deleting = del;
}

#if GTK_CHECK_VERSION(3,0,0)
gchar **gtk_selection_data_get_uris (const GtkSelectionData *data)
#else
gchar **gtk_selection_data_get_uris (GtkSelectionData *data)
#endif
{
	return g_strdupv (dropped);
}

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

static void run (const gchar *command)
{
	gint status = -1;
	gchar *arguments[] = {"sh", "-ec", (gchar *) command, NULL};
	CHECK (g_spawn_sync (g_getenv ("E2_DROP_TEST"), arguments, NULL, G_SPAWN_SEARCH_PATH,
		NULL, NULL, NULL, NULL, &status, NULL));
	if (status != 0)
		fail (__LINE__, command, current);
}

static gchar *path_in (const gchar *name)
{
	return g_build_filename (g_getenv ("E2_DROP_TEST"), name, NULL);
}

static gboolean exists (const gchar *name)
{
	gchar *path = path_in (name);
	gboolean result = g_file_test (path, G_FILE_TEST_EXISTS);
	g_free (path);
	return result;
}

/* Set the items to drop */
static void drag (const gchar *name, ...)
{
	va_list args;
	GPtrArray *uris = g_ptr_array_new ();
	va_start (args, name);
	for (; name != NULL; name = va_arg (args, const gchar *))
	{
		gchar *path = path_in (name);
		gchar *uri = g_filename_to_uri (path, NULL, NULL);
		/* directories may have a separator at their end */
		if (g_str_has_suffix (name, "/") && !g_str_has_suffix (uri, "/"))
		{
			gchar *joined = g_strconcat (uri, "/", NULL);
			g_free (uri);
			uri = joined;
		}
		g_ptr_array_add (uris, uri);
		g_free (path);
	}
	va_end (args);
	g_ptr_array_add (uris, NULL);
	g_strfreev (dropped);
	dropped = (gchar **) g_ptr_array_free (uris, FALSE);
}

/* The position of a row, as reported for a drag. OFFSET is the part of its height */
static void find_row (ViewInfo *view, const gchar *name, gdouble offset, gint *x, gint *y)
{
	GtkTreeIter iter;
	GdkRectangle area;
	GtkTreeView *treeview = GTK_TREE_VIEW (view->treeview);
	CHECK (e2_tree_find_iter_from_str (view->model, FILENAME, name, &iter, FALSE));
	GtkTreePath *path = gtk_tree_model_get_path (view->model, &iter);
	gtk_tree_view_get_cell_area (treeview, path, gtk_tree_view_get_column (treeview, 0), &area);
	gtk_tree_path_free (path);
	gtk_tree_view_convert_bin_window_to_widget_coords (treeview,
		area.x + 5, area.y + (gint) (area.height * offset), x, y);
}

static gint drop_x, drop_y;

static gboolean emit_drop (GtkWidget *widget, GdkEvent *event, gpointer data)
{
	GtkWidget *treeview = app.pane1.view.treeview;
	/* other events may arrive while a menu is shown */
	g_signal_handlers_disconnect_by_func (widget, emit_drop, NULL);
	g_signal_emit_by_name (treeview, "drag-data-received", NULL, drop_x, drop_y, NULL, 0, GDK_CURRENT_TIME);
	return TRUE;
}

/* Drop the items. This happens in the handler of an event */
static void drop (gint x, gint y)
{
	drop_x = x;
	drop_y = y;
	finished = 0;
	g_signal_connect (app.main_window, "event", G_CALLBACK (emit_drop), NULL);
	GdkEvent *event = gdk_event_new (GDK_BUTTON_RELEASE);
	event->any.window = g_object_ref (gtk_widget_get_window (app.main_window));
#if GTK_CHECK_VERSION(3,0,0)
	gdk_event_set_device (event, gdk_seat_get_pointer (gdk_display_get_default_seat (gdk_display_get_default ())));
#endif
	gtk_main_do_event (event);
	gdk_event_free (event);
	CHECK (finished == 1);
}

/* The row at the pointer is the destination, not one above or below */
static void check_rows (void)
{
	static const gdouble offsets[] = {0.05, 0.5, 0.95};
	static const gchar *names[] = {"dir1/", "dir2/", "dir3/"};
	ViewInfo *view = &app.pane1.view;
	guint i, j;
	gint x, y;
	run ("mkdir -p outside; for i in 1 2 3; do for j in 0 1 2; do echo $i > outside/file$i$j; done; done");
	for (i = 0; i < G_N_ELEMENTS (names); i++)
		for (j = 0; j < G_N_ELEMENTS (offsets); j++)
		{
			GtkTreeIter iter;
			gchar *name;
			find_row (view, names[i], offsets[j], &x, &y);
			e2_dnd_drag_motion_cb (view->treeview, NULL, x, y, 1, view);
			CHECK (view->drop_row >= 0 && view->lit);
			CHECK (gtk_tree_model_iter_nth_child (GTK_TREE_MODEL (view->store), &iter, NULL, view->drop_row));
			gtk_tree_model_get (GTK_TREE_MODEL (view->store), &iter, FILENAME, &name, -1);
			if (strcmp (name, names[i]))
				g_error ("%s is highlighted at %.2f of %s", name, offsets[j], names[i]);
			g_free (name);
			gchar *file = g_strdup_printf ("outside/file%u%u", i + 1, j);
			gchar *copy = g_strdup_printf ("one/%sfile%u%u", names[i], i + 1, j);
			drag (file, NULL);
			drop (x, y);
			CHECK (succeeded && !deleting);
			WAIT_FOR (exists (copy));
			g_free (file);
			g_free (copy);
			e2_dnd_drag_leave_cb (view->treeview, NULL, 1, view);
			CHECK (!view->lit);
		}
}

/* Items from several directories */
static void check_sources (void)
{
	gint x, y;
	ViewInfo *view = &app.pane1.view;
	run ("mkdir -p s/a/deeper s/longer-name t; echo 1 > s/a/one; echo 2 > s/longer-name/two;"
		"echo 3 > s/a/deeper/three; echo 4 > t/four; echo 5 > 't/five %20'; echo start > one/dir2/old");
	find_row (view, "dir2/", 0.5, &x, &y);
	drag ("s/longer-name/two", "s/a/one", "t/four", "s/a/deeper/", "t/five %20", "one/dir2/old", "", NULL);
	/* this one can't be used */
	g_free (dropped[6]);
	dropped[6] = g_strdup ("file:///");
	offered = GDK_ACTION_MOVE;
	drop (x, y);
	offered = GDK_ACTION_COPY;
	CHECK (succeeded && !deleting);
	WAIT_FOR (exists ("one/dir2/four") && exists ("one/dir2/five %20"));
	WAIT_FOR (!exists ("t/four") && !exists ("t/five %20"));
	run ("test \"$(cat one/dir2/one one/dir2/two one/dir2/deeper/three one/dir2/four 'one/dir2/five %20' one/dir2/old | tr -d '\\n')\" = 12345start;"
		"test -z \"$(find s t -type f)\"; test -d s/a; test -d t");
	/* nothing to do */
	drag ("one/dir2/one", NULL);
	drop (x, y);
	CHECK (!succeeded);
	run ("test -f one/dir2/one");
}

static gint choice;

static gboolean answer (gpointer data)
{
	CLOSEBGL
	GtkWidget *menu = gtk_grab_get_current ();
	gboolean shown = menu != NULL && GTK_IS_MENU (menu);
	if (shown)
	{
		if (choice < 0)
			gtk_menu_shell_cancel (GTK_MENU_SHELL (menu));
		else
		{
			GList *items = gtk_container_get_children (GTK_CONTAINER (menu));
			gtk_menu_shell_activate_item (GTK_MENU_SHELL (menu), g_list_nth_data (items, choice), TRUE);
			g_list_free (items);
		}
	}
	OPENBGL
	return !shown;
}

/* The user's choice, or none */
static void check_menu (void)
{
	gint x, y;
	ViewInfo *view = &app.pane1.view;
	run ("mkdir -p m; for i in 0 1 2 3 4; do echo $i > m/item$i; done");
	find_row (view, "dir3/", 0.5, &x, &y);
	offered = GDK_ACTION_ASK | GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK;
	btn2_released = TRUE;
	/* copy, move, link, cancel */
	for (choice = 3; choice >= -1; choice--)
	{
		gchar *file = g_strdup_printf ("m/item%d", choice < 0 ? 4 : choice);
		gchar *result = g_strdup_printf ("one/dir3/item%d", choice);
		drag (file, NULL);
		g_timeout_add (20, answer, NULL);
		drop (x, y);
		CHECK (!deleting && succeeded == (choice >= 0 && choice < 3));
		if (succeeded)
			WAIT_FOR (exists (result) && (choice != 1 || !exists (file)));
		g_free (file);
		g_free (result);
	}
	offered = GDK_ACTION_COPY;
	run ("cd m; test \"$(ls | tr '\\n' ' ')\" = 'item0 item2 item3 item4 ';"
		"cd ../one/dir3; test -L item2; test ! -e item3; test ! -e item4; test \"$(cat item0 item1 | tr -d '\\n')\" = 01");
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"rows", check_rows},
	{"sources", check_sources},
	{"menu", check_menu},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| g_atomic_int_get (&app.pane1.view.listcontrols.cd_working))
		return TRUE;
	guint i;
	const gchar *only = g_getenv ("E2_DROP_CHECK");
	CLOSEBGL
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
		if (only == NULL || !strcmp (checks[i].name, only))
		{
			current = checks[i].name;
			checks[i].run ();
			g_print ("%s: checked\n", checks[i].name);
		}
	OPENBGL
	g_print ("drop checks passed\n");
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
