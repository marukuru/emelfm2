#define _GNU_SOURCE
/* Printing of files from the viewer, into a PDF file */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_fileview.h"
#include "e2_filestore.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_view_dialog.h"
#include <dlfcn.h>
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
static gchar *output;

/* Used by the viewer instead of the function of GTK, which would show a dialog */
GtkPrintOperationResult gtk_print_operation_run (GtkPrintOperation *operation,
	GtkPrintOperationAction action, GtkWindow *parent, GError **error)
{
	GtkPrintOperationResult (*run) (GtkPrintOperation *, GtkPrintOperationAction, GtkWindow *, GError **)
		= dlsym (RTLD_NEXT, "gtk_print_operation_run");
	CHECK (action == GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG);
	gtk_print_operation_set_export_filename (operation, output);
	return run (operation, GTK_PRINT_OPERATION_ACTION_EXPORT, parent, error);
}

static GtkWidget *find (GtkWidget *widget, const gchar *name)
{
	GtkWidget *found = NULL;
	if (!g_strcmp0 (gtk_widget_get_name (widget), name))
		return widget;
	if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && found == NULL; child = child->next)
			found = find (child->data, name);
		g_list_free (children);
	}
	return found;
}

static GtkWidget *find_view (void)
{
	GList *windows = gtk_window_list_toplevels (), *window;
	GtkWidget *found = NULL;
	for (window = windows; window != NULL && found == NULL; window = window->next)
		found = find (window->data, "file-viewer-text");
	g_list_free (windows);
	return found;
}

static gboolean has_text (GtkWidget *widget, const gchar *text)
{
	gboolean found = FALSE;
	if (GTK_IS_LABEL (widget))
		return !strcmp (gtk_label_get_text (GTK_LABEL (widget)), text);
	if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && !found; child = child->next)
			found = has_text (child->data, text);
		g_list_free (children);
	}
	return found;
}

static void activate_print (GtkWidget *view)
{
	GList *windows, *window, *children, *child;
	gboolean handled, found = FALSE;
	g_signal_emit_by_name (view, "popup-menu", &handled);
	pump ();
	windows = gtk_window_list_toplevels ();
	for (window = windows; window != NULL && !found; window = window->next)
	{
		GtkWidget *menu = gtk_bin_get_child (GTK_BIN (window->data));
		if (menu == NULL || !GTK_IS_MENU (menu) || !gtk_widget_get_mapped (menu))
			continue;
		children = gtk_container_get_children (GTK_CONTAINER (menu));
		for (child = children; child != NULL && !found; child = child->next)
		{
			if (has_text (child->data, "Print.."))
			{
				found = TRUE;
				gtk_menu_shell_activate_item (GTK_MENU_SHELL (menu), child->data, TRUE);
			}
		}
		g_list_free (children);
	}
	g_list_free (windows);
	CHECK (found);
}

/* Print the characters from start up to end, or everything if these are the same */
static void print (const gchar *name, const gchar *result, gint start, gint end, gboolean close)
{
	gchar *path = g_build_filename (root, name, NULL);
	current = result;
	output = g_build_filename (root, result, NULL);
#ifdef E2_VFS
	VPATH file = {path, NULL};
	CHECK (e2_view_dialog_create (&file));
#else
	CHECK (e2_view_dialog_create (path));
#endif
	WAIT_FOR (find_view () != NULL);
	pump ();
	GtkWidget *view = find_view ();
	if (start != end)
	{
		GtkTextIter from, to;
		GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
		gtk_text_buffer_get_iter_at_offset (buffer, &from, start);
		gtk_text_buffer_get_iter_at_offset (buffer, &to, end);
		gtk_text_buffer_select_range (buffer, &from, &to);
	}
	activate_print (view);
	GtkWidget *dialog = gtk_widget_get_toplevel (view);
	if (!close)
		WAIT_FOR (g_file_test (output, G_FILE_TEST_EXISTS));
	gint64 until = g_get_monotonic_time () + 700000;
	if (close)
	{
		gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
		WAIT_FOR (g_file_test (output, G_FILE_TEST_EXISTS));
	}
	while (g_get_monotonic_time () < until)
		pump ();
	if (!close)
		gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
	WAIT_FOR (find_view () == NULL);
	g_free (output);
	g_free (path);
}

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (curr_view))
		return TRUE;
	CLOSEBGL
	root = g_getenv ("E2_PRINT_TEST");
	print ("lines.txt", "lines.pdf", 0, 0, FALSE);
	print ("many.txt", "many.pdf", 0, 0, FALSE);
	print ("wrapped.txt", "wrapped.pdf", 0, 0, FALSE);
	/* from the second character of line 3 up to the second last one of line 200, 10 characters each */
	print ("many.txt", "selection.pdf", 2 * 10 + 1, 199 * 10 + 7, FALSE);
	print ("many.txt", "part.pdf", 1, 7, FALSE);
	print ("empty.txt", "empty.pdf", 0, 0, FALSE);
	print ("many.txt", "closed.pdf", 0, 0, TRUE);
	g_print ("printing finished\n");
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
