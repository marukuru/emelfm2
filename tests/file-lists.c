/* State of the file lists after switching panes, sorting and refreshing. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_command_line.h"
#include "e2_config_dialog.h"
#include "e2_dialog.h"
#include "e2_filestore.h"
#include "e2_option.h"
#include "e2_output.h"
#include "e2_plugins.h"
#include <glib/gstdio.h>
#include <dirent.h>
#include <dlfcn.h>
#include <grp.h>
#include <langinfo.h>
#include <mntent.h>
#include <pwd.h>
#include <string.h>
#include <unistd.h>
#include <utime.h>

static gboolean busy (ViewInfo *view)
{
	return g_atomic_int_get (&view->listcontrols.cd_working)
		|| g_atomic_int_get (&view->listcontrols.refresh_working);
}

/* Stand-ins for clicks on column headers while a refresh thread is about to
 * suspend the sorting, and when it's about to resume that. */
static void (*suspending) (void);
static void (*resuming) (void);

static void intercept (void (**function) (void))
{
	void (*now) (void) = *function;
	*function = NULL;
	if (now != NULL)
		now ();
}

void gtk_tree_sortable_set_sort_column_id (GtkTreeSortable *sortable, gint column, GtkSortType order)
{
	static void (*next) (GtkTreeSortable *, gint, GtkSortType);
	if (next == NULL)
		next = dlsym (RTLD_NEXT, "gtk_tree_sortable_set_sort_column_id");
	if (column == GTK_TREE_SORTABLE_UNSORTED_SORT_COLUMN_ID && sortable == (gpointer) app.pane1.view.store)
		intercept (&suspending);
	next (sortable, column, order);
}

void gtk_tree_model_filter_refilter (GtkTreeModelFilter *filter)
{
	static void (*next) (GtkTreeModelFilter *);
	if (next == NULL)
		next = dlsym (RTLD_NEXT, "gtk_tree_model_filter_refilter");
	if (filter == (gpointer) app.pane1.view.model)
		intercept (&resuming);
	next (filter);
}

/* Separator of thousands, instead of that of the current locale */
static const gchar *separator;

char *nl_langinfo (nl_item item)
{
	static char *(*next) (nl_item);
	if (next == NULL)
		next = dlsym (RTLD_NEXT, "nl_langinfo");
	return (item == THOUSEP && separator != NULL) ? (char *) separator : next (item);
}

/* Reading of a directory which is as slow as wanted */
static const gchar *slow_directory;
static gint reading, blocked;

DIR *opendir (const char *name)
{
	static DIR *(*next) (const char *);
	if (next == NULL)
		next = dlsym (RTLD_NEXT, "opendir");
	if (slow_directory != NULL && strcmp (name, slow_directory) == 0)
	{
		g_atomic_int_set (&reading, 1);
		while (g_atomic_int_get (&blocked))
			g_usleep (10000);
	}
	return next (name);
}

/* Current time, instead of the real one */
static time_t pretended;

time_t time (time_t *store)
{
	time_t now = (pretended != 0) ? pretended : g_get_real_time () / G_USEC_PER_SEC;
	if (store != NULL)
		*store = now;
	return now;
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

static void load_plugin (const gchar *name)
{
	E2P_InitData data;
	gchar *path = g_strdup_printf ("%s/e2p_%s.so", g_getenv ("E2_PLUGINS_DIR"), name);
	g_assert_true (e2_plugins_open_module (path, &data));
	g_assert_nonnull (data.init (E2P_SETUP));
	g_free (path);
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

/* Refresh until the list has the expected content, or never gets that */
static void refresh_order (const gchar *expected)
{
	ViewInfo *view = &app.pane1.view;
	gint64 deadline = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;
	gboolean match;
	run_action ("panes.refresh");
	do
	{
		pump ();
		gchar *names = listed (view);
		match = strcmp (names, expected) == 0;
		g_free (names);
	} while (g_get_monotonic_time () < deadline
		&& (!match || busy (view) || suspending != NULL || resuming != NULL));
	expect_order (expected);
	g_assert_null (suspending);
	g_assert_null (resuming);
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
	refresh_order ("a.dir b c.dir none one.txt three.txt two.txt a.zip");
	delete (view, "three.txt");
	refresh_order (ascending);

	run_action ("filelist.sortext");
	expect_order ("c.dir b a.dir a.zip two.txt one.txt none");
	/* back to names, in the current direction */
	run_action ("filelist.sortname");
	g_assert_false (view->extsort);
	expect_order ("c.dir b a.dir two.txt one.txt none a.zip");
	run_action ("filelist.sortname");
	expect_order ("a.dir b c.dir a.zip none one.txt two.txt");

	/* the plugin does the same as the pane action, also from another column */
	load_plugin ("extsort");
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
}

/* Select the items whose names are among the space-separated ones */
static void select_names (ViewInfo *view, const gchar *names)
{
	gchar **wanted = g_strsplit (names, " ", -1);
	GtkTreeIter iter;
	gtk_tree_selection_unselect_all (view->selection);
	g_assert_true (gtk_tree_model_get_iter_first (view->model, &iter));
	do
	{
		FileInfo *info;
		gchar **name;
		gtk_tree_model_get (view->model, &iter, FINFO, &info, -1);
		for (name = wanted; *name != NULL; name++)
			if (strcmp (*name, info->filename) == 0)
				gtk_tree_selection_select_iter (view->selection, &iter);
	} while (gtk_tree_model_iter_next (view->model, &iter));
	g_strfreev (wanted);
}

static void expect_selected (ViewInfo *view, const gchar *expected)
{
	GString *names = g_string_new (NULL);
	GtkTreeModel *model;
	GList *rows = gtk_tree_selection_get_selected_rows (view->selection, &model), *row;
	for (row = rows; row != NULL; row = row->next)
	{
		GtkTreeIter iter;
		FileInfo *info;
		g_assert_true (gtk_tree_model_get_iter (model, &iter, row->data));
		gtk_tree_model_get (model, &iter, FINFO, &info, -1);
		g_string_append_printf (names, "%s%s", (names->len > 0) ? " " : "", info->filename);
		gtk_tree_path_free (row->data);
	}
	g_list_free (rows);
	g_assert_cmpstr (names->str, ==, expected);
	g_string_free (names, TRUE);
}

/* A thread which works on a list needs the display lock before it's finished */
static gpointer finish_work (gpointer working)
{
	g_usleep (100000);
	CLOSEBGL
	g_atomic_int_set ((gint *) working, 0);
	OPENBGL
	return NULL;
}

static GThread *start_work (ViewInfo *view)
{
	gint *working = (gint *) &view->listcontrols.refresh_working;
	alarm (10);	/* don't wait forever */
	while (!g_atomic_int_compare_and_exchange (working, 0, 1))
		pump ();
	return g_thread_new ("work", finish_work, working);
}

static void expect_no_work (ViewInfo *view, GThread *thread)
{
	g_assert_cmpint (g_atomic_int_get (&view->listcontrols.refresh_working), ==, 0);
	g_thread_join (thread);
	alarm (0);
}

/* Actions which handle whole lists wait until a refresh is finished */
static void check_actions_during_refresh (void)
{
	ViewInfo *view = &app.pane1.view;
	gint64 deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
	GThread *thread;
	select_names (view, "one.txt");
	thread = start_work (view);
	run_action ("filelist.select_type");
	expect_no_work (view, thread);
	expect_selected (view, "one.txt two.txt");

	load_plugin ("tag");
	select_names (view, "b two.txt");
	thread = start_work (view);
	run_action ("file.tag");
	expect_no_work (view, thread);
	select_names (view, "one.txt");
	thread = start_work (view);
	run_action ("filelist.retag");
	expect_no_work (view, thread);
	expect_selected (view, "b two.txt");

	load_plugin ("selmatch");
	create (&app.pane2.view, "none");
	run_action ("panes.refresh");
	do
	{
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		pump ();
		select_names (&app.pane2.view, "none");
	} while (busy (&app.pane2.view)
		|| gtk_tree_selection_count_selected_rows (app.pane2.view.selection) == 0);
	thread = start_work (view);
	run_action ("filelist.selmatch");
	expect_no_work (view, thread);
	expect_selected (view, "none");
	select_names (view, "b");
	thread = start_work (&app.pane2.view);
	run_action ("filelist.selmatch");
	expect_no_work (&app.pane2.view, thread);
	expect_selected (view, "none");
	gtk_tree_selection_unselect_all (view->selection);
	delete (&app.pane2.view, "none");
}

static void wait_until_idle (ViewInfo *view)
{
	gint64 deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
	do
	{
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		pump ();
	} while (busy (view));
}

/* Until the content of another directory is available, the pane represents the
 * old one, and so do all actions for the listed items. */
static void check_slow_directory (void)
{
	ViewInfo *view = &app.pane1.view;
	E2_OptionSet *confirm = e2_option_get ("confirm-delete");
	gboolean old_confirm = confirm->ival;
	gchar *old = g_strdup (view->dir);
	gchar *slow = g_strconcat (g_getenv ("E2_FILE_LISTS_TEST"), "/slow/", NULL);
	gchar *here = g_build_filename (view->dir, "two.txt", NULL);
	gchar *there = g_build_filename (slow, "two.txt", NULL);
	gint64 deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
	g_assert_true (g_file_test (here, G_FILE_TEST_EXISTS));
	g_assert_true (g_file_test (there, G_FILE_TEST_EXISTS));
	select_names (view, "two.txt");
	slow_directory = slow;
	blocked = 1;
	OPENBGL
	e2_pane_change_dir (&app.pane1, slow);
	CLOSEBGL
	while (g_atomic_int_get (&reading) == 0)
	{
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		pump ();
	}
	expect_selected (view, "two.txt");
	g_assert_cmpstr (view->dir, ==, old);
	confirm->ival = FALSE;
	run_action ("file.delete");
	while (g_file_test (here, G_FILE_TEST_EXISTS) && g_file_test (there, G_FILE_TEST_EXISTS))
	{
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		pump ();
	}
	g_assert_true (g_file_test (there, G_FILE_TEST_EXISTS));
	g_assert_false (g_file_test (here, G_FILE_TEST_EXISTS));
	confirm->ival = old_confirm;

	g_atomic_int_set (&blocked, 0);
	wait_until_idle (view);
	g_assert_cmpstr (view->dir, ==, slow);
	expect_order ("two.txt");
	slow_directory = NULL;
	OPENBGL
	e2_pane_change_dir (&app.pane1, old);
	CLOSEBGL
	do
		wait_until_idle (view);
	while (strcmp (view->dir, old) != 0);
	create (view, "two.txt");
	refresh_order ("a.dir b c.dir a.zip none one.txt two.txt");
	g_free (old);
	g_free (slow);
	g_free (here);
	g_free (there);
}

static void apply_option (const gchar *name, gboolean value)
{
	gboolean advanced = e2_option_bool_get ("advanced-config");
	e2_option_bool_set ("advanced-config", TRUE);	/* show all of them */
	e2_config_dialog_create (NULL);
	GtkWidget *widget = e2_option_get (name)->widget;
	gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (widget), value);
	gtk_dialog_response (GTK_DIALOG (gtk_widget_get_toplevel (widget)), E2_RESPONSE_APPLY);
	e2_option_bool_set ("advanced-config", advanced);
	g_assert_cmpint (e2_option_bool_get (name), ==, value);
}

static void wait_until_reading (void)
{
	gint64 deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
	while (g_atomic_int_get (&reading) == 0)
	{
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		pump ();
	}
	g_atomic_int_set (&reading, 0);
}

/* The lists are read again after a change of some option for them. Meanwhile,
 * nothing else changes. Another directory which is being read is still wanted. */
static void check_changed_option (void)
{
	ViewInfo *view = &app.pane1.view;
	gchar *here = g_strdup (view->dir);
	gchar *there = g_strconcat (g_getenv ("E2_FILE_LISTS_TEST"), "/slow/", NULL);
	guint i;
	slow_directory = here;
	reading = 0;
	blocked = 1;
	apply_option ("sort-dirs-first", FALSE);
	wait_until_reading ();
	g_assert_cmpstr (view->dir, ==, here);
	expect_order ("a.dir b c.dir a.zip none one.txt two.txt");
	g_atomic_int_set (&blocked, 0);
	wait_until_idle (view);
	g_assert_cmpstr (view->dir, ==, here);
	expect_order ("a.dir a.zip b c.dir none one.txt two.txt");

	slow_directory = there;
	reading = 0;
	blocked = 1;
	OPENBGL
	e2_pane_change_dir (&app.pane1, there);
	CLOSEBGL
	wait_until_reading ();
	apply_option ("sort-dirs-first", TRUE);
	for (i = 0; i < 20; i++)
		pump ();
	g_atomic_int_set (&blocked, 0);
	wait_until_reading ();	/* once more */
	wait_until_idle (view);
	g_assert_cmpstr (view->dir, ==, there);
	expect_order ("two.txt");
	slow_directory = NULL;
	OPENBGL
	e2_pane_change_dir (&app.pane1, here);
	CLOSEBGL
	do
		wait_until_idle (view);
	while (strcmp (view->dir, here) != 0);
	expect_order ("a.dir b c.dir a.zip none one.txt two.txt");
	g_free (here);
	g_free (there);
}

/* The configuration file isn't monitored while the program changes that, but
 * afterwards, regardless of whether the lists are monitored */
static void check_config_monitoring (void)
{
	extern volatile gint cfg_refresh_refcount;
	const gboolean lists[] = {FALSE, FALSE, TRUE, TRUE};
	gboolean old_lists = e2_option_bool_get ("auto-refresh");
	gboolean old_config = e2_option_bool_get ("auto-refresh-config");
	guint i;
	apply_option ("auto-refresh-config", TRUE);
	for (i = 0; i < G_N_ELEMENTS (lists); i++)
	{
		apply_option ("auto-refresh", lists[i]);
		g_assert_cmpint (cfg_refresh_refcount, ==, 0);
	}
	apply_option ("auto-refresh", old_lists);
	apply_option ("auto-refresh-config", old_config);
	wait_until_idle (&app.pane1.view);
	wait_until_idle (&app.pane2.view);
}

/* Get what's printed until there's some expected text. With terminals, each
 * pane has got a log of its own. */
static void expect_output (const gchar *expected)
{
	gint64 deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
	gboolean found;
	do
	{
		GList *item;
		GString *texts = g_string_new (NULL);
		pump ();
		for (item = app.tabslist; item != NULL; item = item->next)
		{
			GtkTextBuffer *buffer = (item->data == curr_tab) ? app.tab.buffer
				: ((E2_OutputTabRuntime *) item->data)->buffer;
			GtkTextIter start, end;
			gtk_text_buffer_get_bounds (buffer, &start, &end);
			gchar *text = gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
			g_string_append (texts, text);
			g_free (text);
		}
		found = strstr (texts->str, expected) != NULL;
		if (!found && g_get_monotonic_time () > deadline)
			g_error ("'%s' is missing in '%s'", expected, texts->str);
		g_string_free (texts, TRUE);
	} while (!found);
}

/* The size of items is the size of their content, without holes, and for the
 * items which were selected initially, no matter what happens to the panes. */
static void check_disk_usage (void)
{
	ViewInfo *view = &app.pane1.view;
	gchar *old = g_strdup (view->dir);
	gchar *path = g_build_filename (view->dir, "sparse", NULL);
	gchar content[4096] = "sparse";
	struct stat info;
	load_plugin ("du");
	g_assert_true (g_file_set_contents (path, content, sizeof (content), NULL));
	g_assert_cmpint (truncate (path, 1048576), ==, 0);
	g_assert_cmpint (lstat (path, &info), ==, 0);
	refresh_order ("a.dir b c.dir a.zip none one.txt sparse two.txt");
	select_names (view, "sparse");
	run_action ("file.du");
	if (info.st_blocks == 8)
		expect_output ("total size: 4.000 kilobytes\nin 1 file and 0 directories\n");
	else
	{
		expect_output ("in 1 file and 0 directories\n");
		g_test_message ("no check of the size, %d blocks are used", (gint) info.st_blocks);
	}
	delete (view, "sparse");
	refresh_order ("a.dir b c.dir a.zip none one.txt two.txt");

	/* Another pane, directory and list, before the first item is done */
	gint blocks1 = g_atomic_int_get (&app.pane1.view.listcontrols.refresh_refcount);
	gint blocks2 = g_atomic_int_get (&app.pane2.view.listcontrols.refresh_refcount);
	gint64 deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
	g_free (path);
	path = g_build_filename (old, "a.dir", NULL);
	select_names (view, "a.dir none one.txt two.txt");
	reading = 0;
	blocked = 1;
	slow_directory = path;
	run_action ("file.du");
	while (g_atomic_int_get (&reading) == 0)
	{
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		pump ();
	}
	OPENBGL
	e2_pane_change_dir (&app.pane1, app.pane2.view.dir);
	CLOSEBGL
	do
		wait_until_idle (view);
	while (strcmp (view->dir, app.pane2.view.dir) != 0);
	run_action ("panes.switch");
	check_pane (&app.pane2);
	while (g_atomic_pointer_get (&app.used_stores) != NULL)
		pump ();
	g_atomic_int_set (&blocked, 0);
	expect_output ("in 3 files and 1 directory\n");
	slow_directory = NULL;
	run_action ("panes.switch");
	check_pane (&app.pane1);
	g_assert_cmpint (g_atomic_int_get (&app.pane1.view.listcontrols.refresh_refcount), ==, blocks1);
	g_assert_cmpint (g_atomic_int_get (&app.pane2.view.listcontrols.refresh_refcount), ==, blocks2);
	OPENBGL
	e2_pane_change_dir (&app.pane1, old);
	CLOSEBGL
	do
		wait_until_idle (view);
	while (strcmp (view->dir, old) != 0);
	refresh_order ("a.dir b c.dir a.zip none one.txt two.txt");
	g_free (old);
	g_free (path);
}

/* State of modifier keys and mouse buttons at the time of an event */
static GdkModifierType pressed;

gboolean gtk_get_current_event_state (GdkModifierType *state)
{
	static gboolean (*next) (GdkModifierType *);
	if (next == NULL)
		next = dlsym (RTLD_NEXT, "gtk_get_current_event_state");
	if (pressed == 0)
		return next (state);
	*state = pressed;
	return TRUE;
}

static void collect (GtkWidget *widget, gpointer found)
{
	g_ptr_array_add ((GPtrArray *) found, widget);
	if (GTK_IS_CONTAINER (widget))
		gtk_container_foreach (GTK_CONTAINER (widget), collect, found);
}

/* Get the nth descendant of the specified type */
static GtkWidget *descendant (GtkWidget *parent, GType type, guint n)
{
	GPtrArray *found = g_ptr_array_new ();
	GtkWidget *widget = NULL;
	guint i;
	collect (parent, found);
	for (i = 0; i < found->len && widget == NULL; i++)
		if (G_TYPE_CHECK_INSTANCE_TYPE (g_ptr_array_index (found, i), type) && n-- == 0)
			widget = g_ptr_array_index (found, i);
	g_ptr_array_free (found, TRUE);
	g_assert_nonnull (widget);
	return widget;
}

static const struct
{
	const gchar *name, *size, *date;	/* NULL if not used */
	gboolean invert, any_case;
	gint size_choice, date_choice;
	GdkModifierType state;
	const gchar *selected;
} criteria[] =
{
	{"*.txt", NULL, NULL, FALSE, FALSE, 0, 0, 0, "one.txt two.txt"},
	/* the mouse button is pressed until after a click */
	{"*.zip,", NULL, NULL, FALSE, FALSE, 0, 0, GDK_BUTTON1_MASK, "a.zip"},
	{"t*", NULL, NULL, FALSE, FALSE, 0, 0, GDK_BUTTON1_MASK | GDK_CONTROL_MASK, "a.zip two.txt"},
	{"O*,A*.DIR", NULL, NULL, FALSE, FALSE, 0, 0, 0, ""},
	{"O*,A*.DIR", NULL, NULL, FALSE, TRUE, 0, 0, 0, "a.dir one.txt"},
	{"*.*, !*.dir", NULL, NULL, FALSE, FALSE, 0, 0, 0, "a.zip one.txt two.txt"},
	{"*.txt", NULL, NULL, TRUE, FALSE, 0, 0, 0, "a.dir b c.dir a.zip none"},
	{"*n*", "4", NULL, FALSE, FALSE, 1, 0, 0, "none"},
	{"*n*", "4", NULL, FALSE, FALSE, 2, 0, 0, "one.txt"},
	{"*.*", NULL, "15/06/2020", FALSE, FALSE, 0, 0, 0, "a.dir c.dir a.zip two.txt"},	/* since */
	{NULL, NULL, "15/06/2020", FALSE, FALSE, 0, 1, 0, "one.txt"},	/* before */
	{"*.txt", NULL, "15/06/2020 11:00", FALSE, FALSE, 0, 3, 0, "one.txt"},	/* accessed before */
	{NULL, NULL, "wrong", FALSE, FALSE, 0, 0, 0, "one.txt"},	/* not changed */
};

static gboolean use_glob_dialog (gpointer data)
{
	static guint done;
	GtkWidget *dialog = NULL;
	GList *windows, *window;
	CLOSEBGL
	windows = gtk_window_list_toplevels ();
	for (window = windows; window != NULL; window = window->next)
		if (GTK_IS_DIALOG (window->data) && gtk_widget_get_visible (window->data))
			dialog = window->data;
	g_list_free (windows);
	if (dialog != NULL && done == G_N_ELEMENTS (criteria))
	{
		pressed = 0;
		gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CANCEL);
		OPENBGL
		return FALSE;
	}
	if (dialog != NULL)
	{
		const gint checks[] = {0, 3, 4};	/* others are for inversion and case */
		const gchar *texts[] = {criteria[done].name, criteria[done].size, criteria[done].date};
		guint i;
		for (i = 0; i < 3; i++)
		{
			gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (descendant (dialog,
				GTK_TYPE_CHECK_BUTTON, checks[i])), texts[i] != NULL);
			if (texts[i] != NULL)
				gtk_entry_set_text (GTK_ENTRY (descendant (dialog, GTK_TYPE_ENTRY, i)), texts[i]);
		}
		gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (descendant (dialog,
			GTK_TYPE_CHECK_BUTTON, 1)), criteria[done].invert);
		gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (descendant (dialog,
			GTK_TYPE_CHECK_BUTTON, 2)), !criteria[done].any_case);
		gtk_combo_box_set_active (GTK_COMBO_BOX (descendant (dialog, GTK_TYPE_COMBO_BOX, 0)),
			criteria[done].size_choice);
		gtk_combo_box_set_active (GTK_COMBO_BOX (descendant (dialog, GTK_TYPE_COMBO_BOX, 1)), 0);	/* bytes */
		gtk_combo_box_set_active (GTK_COMBO_BOX (descendant (dialog, GTK_TYPE_COMBO_BOX, 2)),
			criteria[done].date_choice);
		pressed = criteria[done].state;
		if (g_strcmp0 (criteria[done].date, "wrong") != 0)
		{
			GThread *thread = start_work (&app.pane1.view);
			gtk_dialog_response (GTK_DIALOG (dialog), E2_RESPONSE_APPLY);
			expect_no_work (&app.pane1.view, thread);
		}
		else
			gtk_dialog_response (GTK_DIALOG (dialog), E2_RESPONSE_APPLY);
		g_print ("criteria %u\n", done);
		expect_selected (&app.pane1.view, criteria[done].selected);
		done++;
	}
	OPENBGL
	return TRUE;
}

/* The glob plugin selects items which meet all of the enabled criteria, in the
 * wanted pane, and replaces the selection unless Ctrl is pressed. */
static void check_glob (void)
{
	E2_OptionSet *type = e2_option_get ("date-string");
	gint old_type = type->ival;
	gchar *path = g_build_filename (app.pane1.view.dir, "one.txt", NULL);
	struct utimbuf times = {1592125200, 1592125200};	/* 14/06/2020 09:00 UTC */
	gint64 deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
	FileInfo *info;
	g_assert_cmpint (g_utime (path, &times), ==, 0);
	g_free (path);
	run_action ("panes.refresh");
	do
	{
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		pump ();
		select_names (&app.pane1.view, "one.txt");
		info = e2_fileview_get_selected_first_local (&app.pane1.view, FALSE);
	} while (busy (&app.pane1.view) || info->statbuf.st_mtime != times.modtime);
	load_plugin ("glob");
	type->ival = 1;
	run_action ("panes.switch");
	select_names (&app.pane1.view, "b");
	g_timeout_add (50, use_glob_dialog, NULL);
	OPENBGL
	e2_action_run_simple_from ("filelist.glob", g_strdup ("1"), app.main_window);
	CLOSEBGL
	run_action ("panes.switch");
	type->ival = old_type;
}

static void sort_by_size (void)
{
	g_assert_true (e2_fileview_sort_column (SIZE, &app.pane1.view));
}

/* Changing the sorting while a refresh updates the list neither mixes up the
 * rows nor gets lost. */
static void check_sort_during_refresh (void)
{
	ViewInfo *view = &app.pane1.view;
	expect_order ("a.dir b c.dir a.zip none one.txt two.txt");
	/* a.zip becomes the largest file */
	gchar *path = g_build_filename (view->dir, "a.zip", NULL);
	gchar *content = g_strnfill (50, 'z');
	g_assert_true (g_file_set_contents (path, content, -1, NULL));
	suspending = sort_by_size;
	refresh_order ("a.dir b c.dir none one.txt two.txt a.zip");
	g_assert_cmpint (view->sort_column, ==, SIZE);
	g_assert_cmpint (view->sort_order, ==, GTK_SORT_ASCENDING);

	/* a.zip becomes the smallest file */
	g_assert_true (g_file_set_contents (path, "z", -1, NULL));
	resuming = sort_by_size;
	refresh_order ("c.dir b a.dir two.txt one.txt none a.zip");
	g_assert_cmpint (view->sort_column, ==, SIZE);
	g_assert_cmpint (view->sort_order, ==, GTK_SORT_DESCENDING);

	g_assert_true (g_file_set_contents (path, "a.zip", -1, NULL));
	refresh_order ("c.dir b a.dir two.txt one.txt a.zip none");
	run_action ("filelist.sortname");
	expect_order ("a.dir b c.dir a.zip none one.txt two.txt");
	g_free (content);
	g_free (path);
}

/* Get the content of one column for an item with the specified properties */
static gchar *described (const gchar *name, const struct stat *statbuf, gint column)
{
	FileInfo *info = ALLOCATE0 (FileInfo);
	g_strlcpy (info->filename, name, sizeof (info->filename));
	info->statbuf = *statbuf;
	GList *entries = g_list_append (NULL, info);
	GtkListStore *store = e2_filestore_fill (entries, &app.pane1.view);
	g_assert_nonnull (store);
	GtkTreeIter iter;
	gchar *text;
	g_assert_true (gtk_tree_model_get_iter_first (GTK_TREE_MODEL (store), &iter));
	gtk_tree_model_get (GTK_TREE_MODEL (store), &iter, column, &text, -1);
	e2_filestore_queue_old_store (store);	/* this clears the info too */
	g_list_free (entries);
	return text;
}

static void expect_description (const struct stat *statbuf, gint column, const gchar *expected)
{
	gchar *text = described ("item", statbuf, column);
	g_assert_cmpstr (text, ==, expected);
	g_free (text);
}

/* Only directories, and links to those, have a trailing separator */
static void check_item_types (void)
{
	const struct
	{
		mode_t mode;
		const gchar *name;
	} types[] =
	{
		{S_IFREG, "item"},
		{S_IFLNK, "item"},
		{S_IFBLK, "item"},
		{S_IFCHR, "item"},
		{S_IFIFO, "item"},
		{S_IFSOCK, "item"},
		{S_IFDIR, "item/"},
		{S_IFDIR | E2_MINGLEDIRS, "item/"},
		{S_IFLNK | E2_DIRLNK, "item/"},
	};
	struct stat statbuf;
	guint i;
	memset (&statbuf, 0, sizeof (statbuf));
	for (i = 0; i < G_N_ELEMENTS (types); i++)
	{
		statbuf.st_mode = types[i].mode | 0600;
		expect_description (&statbuf, FILENAME, types[i].name);
	}
	/* names in some other encoding can be displayed */
	gchar *text = described ("\351t\351", &statbuf, FILENAME);
	g_assert_true (g_utf8_validate (text, -1, NULL));
	g_free (text);
}

static void check_dates (void)
{
	E2_OptionSet *type = e2_option_get ("date-string");
	E2_OptionSet *custom = e2_option_get ("custom-date-format");
	gint old_type = type->ival;
	gchar *old_format = custom->sval;
	struct stat statbuf;
	memset (&statbuf, 0, sizeof (statbuf));
	statbuf.st_mode = S_IFREG | 0644;
	statbuf.st_mtime = 86400;	/* 1970 everywhere */
	statbuf.st_atime = G_MAXLONG;	/* the year is out of range */

	type->ival = 5;	/* use the custom format */
	custom->sval = "a custom format with a lot of text and the year %Y";
	expect_description (&statbuf, MODIFIED, "a custom format with a lot of text and the year 1970");
	gchar *number = g_strdup_printf ("%ld", G_MAXLONG);
	expect_description (&statbuf, ACCESSED, number);
	g_free (number);
	/* much longer than any sensible date */
	custom->sval = g_strnfill (1000, 'x');
	expect_description (&statbuf, MODIFIED, "");
	g_free (custom->sval);

	type->ival = old_type;
	custom->sval = old_format;
}

/* Dates which are used for filtering and for finding are local ones, and
 * periods are counted back from now */
static void check_filter_dates (void)
{
	const struct
	{
		const gchar *text;
		gint format;
		time_t when;
	} dates[] =
	{
		{"24/12/2025", 0, 1766530800},	/* winter */
		{"24/12/2025", 1, 1766530800},
		{"12/24/2025", 2, 1766530800},
		{"2025-12-24", 3, 1766530800},
		{"01/07/2025", 0, 1751320800},	/* summer */
		{" 24/12/2025 10:30 ", 0, 1766530800 + 10 * 3600 + 30 * 60},
		{"24/12/2025 10:30:15", 0, 1766530800 + 10 * 3600 + 30 * 60 + 15},
		{"24/12/2025 morning", 0, -1},
		{"24/12", 0, -1},
		{"12/24/2025", 0, -1},
		{"nonsense", 0, -1},
		{"", 0, -1},
	};
	const struct
	{
		const gchar *now, *period, *start;
	} periods[] =
	{
		{"2026-03-31 00:30", "past 2 hours", "2026-03-30 22:30"},
		{"2026-03-31 00:30", "-2 hours", "2026-03-30 22:30"},
		{"2026-03-31 00:30", "1 hour", "2026-03-30 23:30"},
		{"2026-03-31 00:30", "past hour", "2026-03-30 23:30"},
		/* 30 minutes and one short day */
		{"2026-03-31 00:30", "past 2 days", "2026-03-29"},
		{"2026-03-31 00:30", "31 days", "2026-02-28"},
		{"2026-03-31 00:30", "1 month", "2026-02-28"},
		{"2026-03-31 00:30", "last 5 months", "2025-10-31"},
		{"2026-03-31 00:30", "25 months", "2024-02-29"},
		{"2026-03-31 00:30", "2 years", "2024-03-31"},
		{"2024-02-29 23:59", "1 year", "2023-02-28"},
	};
	gchar *old_zone = g_strdup (g_getenv ("TZ"));
	guint i;
	g_setenv ("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", TRUE);
	tzset ();
	for (i = 0; i < G_N_ELEMENTS (dates); i++)
		g_assert_cmpint (e2_date_filter_dialog_get_time (dates[i].text, dates[i].format), ==, dates[i].when);
	for (i = 0; i < G_N_ELEMENTS (periods); i++)
	{
		pretended = e2_date_filter_dialog_get_time (periods[i].now, 3);
		gchar *text = e2_date_filter_dialog_get_string (pretended, 3);
		g_assert_cmpstr (text, ==, periods[i].now);
		g_free (text);
		text = e2_date_filter_dialog_get_string (e2_date_filter_dialog_get_time (periods[i].period, 3), 3);
		g_assert_cmpstr (text, ==, periods[i].start);
		g_free (text);
	}
	pretended = 0;
	/* no sensible periods, but also no overflows */
	g_assert_cmpint (e2_date_filter_dialog_get_past_time (G_MAXLONG, E2_PERIOD_HOURS), <, 0x7fffffff);
	g_assert_cmpint (e2_date_filter_dialog_get_past_time (G_MINLONG, E2_PERIOD_YEARS), <, 0);
	if (old_zone != NULL)
		g_setenv ("TZ", old_zone, TRUE);
	else
		g_unsetenv ("TZ");
	tzset ();
	g_free (old_zone);
}

static void check_sizes (void)
{
	const struct
	{
		off_t size;
		const gchar *condensed, *full;
	} sizes[] =
	{
		{0, "0", "0"},
		{999, "999", "999"},
		{1024, "1.0k", "1 024"},
		{1000005, "976.6k", "1 000 005"},
		{G_GINT64_CONSTANT (4294967296007), "4096000.0M", "4 294 967 296 007"},
	};
	E2_OptionSet *type = e2_option_get ("size-string");
	gint old_type = type->ival;
	struct stat statbuf;
	guint i;
	memset (&statbuf, 0, sizeof (statbuf));
	statbuf.st_mode = S_IFREG | 0644;
	for (i = 0; i < G_N_ELEMENTS (sizes); i++)
	{
		statbuf.st_size = sizes[i].size;
		type->ival = 0;
		expect_description (&statbuf, SIZE, sizes[i].condensed);
		type->ival = 1;
		/* French, Polish and other locales use a multi-byte character */
		const gchar *separators[] = {"", ",", ".", "\342\200\257"};
		guint j;
		for (j = 0; j < G_N_ELEMENTS (separators); j++)
		{
			separator = separators[j];
			gchar **parts = g_strsplit (sizes[i].full, " ", -1);
			gchar *expected = g_strjoinv ((*separator != '\0') ? separator : ",", parts);
			expect_description (&statbuf, SIZE, expected);
			g_free (expected);
			g_strfreev (parts);
		}
		separator = NULL;
	}
	type->ival = old_type;
}

static void check_owners (void)
{
	struct stat statbuf;
	memset (&statbuf, 0, sizeof (statbuf));
	statbuf.st_mode = S_IFREG | 0644;
	expect_description (&statbuf, OWNER, getpwuid (0)->pw_name);
	expect_description (&statbuf, GROUP, getgrgid (0)->gr_name);
	/* the ids are unsigned */
	statbuf.st_uid = statbuf.st_gid = 4294967200U;
	if (getpwuid (statbuf.st_uid) == NULL)
		expect_description (&statbuf, OWNER, "4294967200");
	if (getgrgid (statbuf.st_gid) == NULL)
		expect_description (&statbuf, GROUP, "4294967200");

	gid_t groups[512];
	gint count = getgroups (G_N_ELEMENTS (groups), groups);
	g_assert_true (e2_fs_ingroup (getgid ()));
	while (count-- > 0)
		g_assert_true (e2_fs_ingroup (groups[count]));
	g_assert_false (e2_fs_ingroup (statbuf.st_gid));
}

/* Instead of the real mountpoints */
static gchar *mount_table;

FILE *setmntent (const char *path, const char *type)
{
	static FILE *(*next) (const char *, const char *);
	if (next == NULL)
		next = dlsym (RTLD_NEXT, "setmntent");
	return (mount_table != NULL) ? fmemopen (mount_table, strlen (mount_table), type) : next (path, type);
}

static void check_mount_paths (void)
{
	const struct
	{
		const gchar *path, *point;
		gboolean fuse;
	} paths[] =
	{
		{"/usb", "/usb", FALSE},
		{"/usb/file", "/usb", FALSE},
		{"/usb 2/file", "/usb 2", FALSE},
		{"/usb3/file", "/", FALSE},
		{"/fuse", "/", TRUE},
		{"/fuse/directory/", "/", TRUE},
		{"/fuse2/", "/", FALSE},
	};
	guint i;
	mount_table = "/dev/a / ext4 rw 0 0\n/dev/b /usb ext4 rw 0 0\n/dev/c /usb\\0402 ext4 rw 0 0\n"
		"remote /fuse fuse rw 0 0\n";
	for (i = 0; i < G_N_ELEMENTS (paths); i++)
	{
		gchar *point = e2_fs_mount_get_enclosing_point (paths[i].path);
		g_assert_cmpstr (point, ==, paths[i].point);
		g_free (point);
		g_assert_true (e2_fs_mount_is_fusepoint ((VPATH *) paths[i].path) == paths[i].fuse);
		g_assert_true (e2_fs_dir_is_native (paths[i].path, TRUE) != paths[i].fuse);
	}
	mount_table = NULL;
}

#define MOUNTPOINTS 100

static gpointer read_mounts (gpointer unused)
{
	guint i, wrong = 0;
	for (i = 0; i < 500; i++)
	{
		GList *points = e2_fs_mount_get_mounts_list (), *point;
		guint count = 0;
		for (point = points; point != NULL; point = point->next)
		{
			gchar *expected = g_strdup_printf ("/point%u", ++count);
			if (strcmp (point->data, expected) != 0)
				wrong++;
			g_free (expected);
		}
		if (count != MOUNTPOINTS)
			wrong++;
		g_list_free_full (points, g_free);
	}
	return GUINT_TO_POINTER (wrong);
}

/* They are needed for reading directories, which is done for both panes at the same time */
static void check_mounts_in_threads (void)
{
	GString *table = g_string_new (NULL);
	GThread *threads[4];
	guint i, wrong = 0;
	for (i = 1; i <= MOUNTPOINTS; i++)
		g_string_append_printf (table, "/dev/a%u /point%u ext4 rw 0 0\n", i, i);
	mount_table = table->str;
	for (i = 0; i < G_N_ELEMENTS (threads); i++)
		threads[i] = g_thread_new (NULL, read_mounts, NULL);
	for (i = 0; i < G_N_ELEMENTS (threads); i++)
		wrong += GPOINTER_TO_UINT (g_thread_join (threads[i]));
	mount_table = NULL;
	g_string_free (table, TRUE);
	g_assert_cmpuint (wrong, ==, 0);
}

/* The menu which has an item for the mountpoint */
static GtkWidget *mounts_menu (const gchar *point, GtkWidget **found)
{
	GtkWidget *menu = NULL;
	GList *windows = gtk_window_list_toplevels (), *window;
	for (window = windows; window != NULL && menu == NULL; window = window->next)
	{
		GtkWidget *child = gtk_bin_get_child (GTK_BIN (window->data));
		if (child == NULL || !GTK_IS_MENU (child))
			continue;
		GList *items = gtk_container_get_children (GTK_CONTAINER (child)), *item;
		for (item = items; item != NULL && menu == NULL; item = item->next)
			if (g_strcmp0 (g_object_get_data (item->data, "_mountpoint_"), point) == 0)
			{
				menu = child;
				*found = item->data;
			}
		g_list_free (items);
	}
	g_list_free (windows);
	g_assert_nonnull (menu);
	return menu;
}

static void press_insert (GtkWidget *menu)
{
	gboolean handled;
	GdkEvent *event = gdk_event_new (GDK_KEY_PRESS);
	event->key.keyval = gdk_keyval_from_name ("Insert");
	event->key.window = g_object_ref (gtk_widget_get_window (app.main_window));
	g_signal_emit_by_name (menu, "key-press-event", event, &handled);
	gdk_event_free (event);
}

/* The path of the selected mountpoint, if there is one, is inserted into the command line */
static void check_mounts_menu (void)
{
	GtkWidget *entry = NULL, *menu, *item;
	GList *line;
	guint i;
	for (line = app.command_lines; line != NULL && entry == NULL; line = line->next)
		if (((E2_CommandLineRuntime *) line->data)->original)
			entry = gtk_bin_get_child (GTK_BIN (((E2_CommandLineRuntime *) line->data)->combo));
	g_assert_nonnull (entry);
	mount_table = "/dev/a / ext4 rw 0 0\n/dev/b /usb ext4 rw 0 0\n";
	for (i = 0; i < 2; i++)
	{
		run_action ("mountpoints.<menu>");
		menu = mounts_menu ("/usb", &item);
		g_assert_true (gtk_widget_get_mapped (menu));
		gtk_entry_set_text (GTK_ENTRY (entry), "");
		press_insert (menu);
		g_assert_cmpstr (gtk_entry_get_text (GTK_ENTRY (entry)), ==, "");
		gtk_menu_shell_select_item (GTK_MENU_SHELL (menu), item);
		press_insert (menu);
		g_assert_cmpstr (gtk_entry_get_text (GTK_ENTRY (entry)), ==, "/usb");
		gtk_entry_set_text (GTK_ENTRY (entry), "");
		gtk_widget_destroy (menu);
		pump ();
	}
	mount_table = NULL;
}

static gboolean is_listed (ViewInfo *view, const gchar *name)
{
	GtkTreeIter iter;
	gboolean valid;
	GtkTreeModel *model = GTK_TREE_MODEL (view->store);
	for (valid = gtk_tree_model_get_iter_first (model, &iter); valid;
		valid = gtk_tree_model_iter_next (model, &iter))
	{
		FileInfo *info;
		gtk_tree_model_get (model, &iter, FINFO, &info, -1);
		if (!strcmp (info->filename, name))
			return TRUE;
	}
	return FALSE;
}

/* A change is noticed also if there was another one in the same second */
static void check_quick_changes (void)
{
	ViewInfo *view = &app.pane2.view;
	const gchar *names[] = {"quick 0", "quick 1", "quick 2"};
	gchar *paths[G_N_ELEMENTS (names)];
	guint i;
	struct stat sb, sb2;
	gint64 end;
	gboolean old = e2_option_bool_get ("auto-refresh");
	apply_option ("auto-refresh", TRUE);
	for (i = 0; i < G_N_ELEMENTS (names); i++)
		paths[i] = g_build_filename (view->dir, names[i], NULL);
	do	/* until they're in the same second */
	{
		for (i = 1; i < G_N_ELEMENTS (names); i++)
			g_unlink (paths[i]);
		while (g_get_real_time () % G_USEC_PER_SEC > 50000)
			g_usleep (5000);
		g_assert_true (g_file_set_contents (paths[0], "", 0, NULL));
		OPENBGL
		e2_action_run_simple_from ("panes.refresh", NULL, app.main_window);
		CLOSEBGL
		end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
		while (!is_listed (view, names[0]))
		{
			g_assert_cmpint (g_get_monotonic_time (), <, end);
			while (gtk_events_pending ())
				gtk_main_iteration ();
			OPENBGL
			g_usleep (2000);
			CLOSEBGL
		}
		wait_until_idle (view);
		g_assert_cmpint (g_stat (view->dir, &sb), ==, 0);
		g_assert_true (g_file_set_contents (paths[1], "", 0, NULL));
		g_assert_cmpint (g_stat (view->dir, &sb2), ==, 0);
	} while (sb.st_mtime != sb2.st_mtime || is_listed (view, names[1]));
	end = g_get_monotonic_time () + 6 * G_USEC_PER_SEC;
	while (!is_listed (view, names[1]))
	{
		g_assert_cmpint (g_get_monotonic_time (), <, end);
		while (gtk_events_pending ())
			gtk_main_iteration ();
		OPENBGL
		g_usleep (10000);
		CLOSEBGL
	}
	for (i = 0; i < G_N_ELEMENTS (names); i++)
	{
		g_unlink (paths[i]);
		g_free (paths[i]);
	}
	apply_option ("auto-refresh", old);
	wait_until_idle (view);
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"switching to a pane whose directory is gone", check_switch_to_missing_directory},
	{"sorting by extension", check_extension_sort},
	{"sorting during a refresh", check_sort_during_refresh},
	{"actions during a refresh", check_actions_during_refresh},
	{"actions while reading another directory", check_slow_directory},
	{"changed option for lists", check_changed_option},
	{"monitoring of the configuration", check_config_monitoring},
	{"quick changes", check_quick_changes},
	{"disk usage", check_disk_usage},
	{"selecting by name, size and date", check_glob},
	{"names of all types of items", check_item_types},
	{"long and invalid dates", check_dates},
	{"dates and periods for filters", check_filter_dates},
	{"grouped digits of sizes", check_sizes},
	{"owners and groups", check_owners},
	{"paths of mountpoints", check_mount_paths},
	{"mountpoints for several threads", check_mounts_in_threads},
	{"menu of mountpoints", check_mounts_menu},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (&app.pane1.view) || busy (&app.pane2.view))
		return TRUE;
	/* part of a name, to run only the matching checks */
	const gchar *wanted = g_getenv ("E2_FILE_LISTS_CHECK");
	CLOSEBGL
	guint i;
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
	{
		if (wanted != NULL && strstr (checks[i].name, wanted) == NULL)
			continue;
		checks[i].run ();
		g_print ("%s: passed\n", checks[i].name);
	}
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
