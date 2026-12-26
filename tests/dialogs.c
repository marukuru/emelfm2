/* Dialogs which are about an item show its name as it is, and can be finished in
 * any way. Those of tasks are created by other threads, while they hold the
 * display lock. */
#define _GNU_SOURCE
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_combobox.h"
#include "e2_command.h"
#include "e2_dialog.h"
#include "e2_filestore.h"
#include "e2_icons.h"
#include "e2_menu.h"
#include "e2_option.h"
#include "e2_plugins.h"
#include "e2_task.h"
#include <dirent.h>
#include <dlfcn.h>
#include <gdk/gdkx.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <unistd.h>
#include <utime.h>

/* Neither a format nor markup */
#define NAME "100%s & <b>%n.txt"

extern pthread_mutex_t task_mutex;

typedef enum { ANSWER, ESCAPE, CLOSE_WINDOW } Ending;

/* What the next dialog is expected to show, and how to get rid of it */
static const gchar *expected;
static Ending ending;
static guint finished;

/* Microseconds, for each directory of the test */
static gint read_delay;

DIR *opendir (const char *path)
{
	DIR *(*original) (const char *) = dlsym (RTLD_NEXT, "opendir");
	if (strstr (path, "emelfm2-dialogs") != NULL)
		g_usleep (g_atomic_int_get (&read_delay));
	return original (path);
}

static guint owner_changes;

int chown (const char *path, uid_t user, gid_t group)
{
	int (*original) (const char *, uid_t, gid_t) = dlsym (RTLD_NEXT, "chown");
	if (user != getuid () || group != getgid ())
		g_error ("%s is given to %u:%u", path, user, group);
	g_atomic_int_inc (&owner_changes);
	return original (path, user, group);
}

/* Nothing here really changes the system clock, or needs to run as root */
static gboolean pretend_root;
static gint64 clock_offset, original_offset, first_clock;
static guint clock_changes;

uid_t getuid (void)
{
	return pretend_root ? 0 : syscall (SYS_getuid);
}

static gint64 read_clock (void)
{
	struct timespec now;
	clock_gettime (CLOCK_REALTIME, &now);
	return (gint64) now.tv_sec * G_USEC_PER_SEC + now.tv_nsec / 1000;
}

int gettimeofday (struct timeval *time, void *zone)
{
	gint64 now = read_clock () + clock_offset;
	if (pretend_root && clock_changes == 0)
	{
		/* the next second begins while the clock is changed */
		gint64 rest = G_USEC_PER_SEC - 1 - now % G_USEC_PER_SEC;
		clock_offset += rest;
		now += rest;
	}
	time->tv_sec = now / G_USEC_PER_SEC;
	time->tv_usec = now % G_USEC_PER_SEC;
	return 0;
}

/* For changes of times */
static gint time_error;

int settimeofday (const struct timeval *time, const struct timezone *zone)
{
	g_assert_true (pretend_root);
	if (time_error != 0 || time->tv_usec < 0 || time->tv_usec >= G_USEC_PER_SEC)
	{
		errno = (time_error != 0) ? time_error : EINVAL;
		return -1;
	}
	gint64 changed = (gint64) time->tv_sec * G_USEC_PER_SEC + time->tv_usec;
	if (clock_changes++ == 0)
	{
		first_clock = changed;
		original_offset = clock_offset;
	}
	clock_offset = changed - read_clock ();
	return 0;
}

int utime (const char *path, const struct utimbuf *times)
{
	int (*original) (const char *, const struct utimbuf *) = dlsym (RTLD_NEXT, "utime");
	if (time_error != 0)
	{
		errno = time_error;
		return -1;
	}
	return original (path, times);
}

static gboolean started;

static void check_lock (const gchar *function)
{
	if (started && display_mutex.__data.__owner != syscall (SYS_gettid))
		g_error ("%s() without the display lock", function);
}

#define NEEDS_LOCK(function, parameters, arguments) \
void function parameters \
{ \
	void (*original) parameters = dlsym (RTLD_NEXT, #function); \
	check_lock (#function); \
	original arguments; \
}

NEEDS_LOCK (gtk_box_pack_start, (GtkBox *box, GtkWidget *child, gboolean expand, gboolean fill, guint padding),
	(box, child, expand, fill, padding))
NEEDS_LOCK (gtk_container_add, (GtkContainer *container, GtkWidget *child), (container, child))
NEEDS_LOCK (gtk_container_set_border_width, (GtkContainer *container, guint width), (container, width))
NEEDS_LOCK (gtk_label_set_markup, (GtkLabel *label, const gchar *text), (label, text))
NEEDS_LOCK (gtk_toggle_button_set_active, (GtkToggleButton *button, gboolean active), (button, active))
NEEDS_LOCK (gtk_widget_destroy, (GtkWidget *widget), (widget))
NEEDS_LOCK (gtk_widget_set_sensitive, (GtkWidget *widget, gboolean sensitive), (widget, sensitive))
NEEDS_LOCK (gtk_widget_show, (GtkWidget *widget), (widget))

static gint64 deadline;

static void set_deadline (void)
{
	deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
}

/* Expects BGL closed, like all functions here */
static void pump (void)
{
	g_assert_cmpint (g_get_monotonic_time (), <, deadline);
	while (gtk_events_pending ())
		gtk_main_iteration ();
	OPENBGL
	g_usleep (10000);
	CLOSEBGL
}

/* Some plugins are built only if that's wanted */
static void load_plugin (const gchar *name)
{
	E2P_InitData data;
	gchar *path = g_strdup_printf ("%s/%s.so", g_getenv ("E2_PLUGINS_DIR"), name);
	if (g_file_test (path, G_FILE_TEST_EXISTS))
	{
		g_assert_true (e2_plugins_open_module (path, &data));
		g_assert_nonnull (data.init (E2P_SETUP));
	}
	else
		g_print ("no plugin %s\n", name);
	g_free (path);
}

static gboolean shows (GtkWidget *widget, const gchar *text)
{
	gboolean found = FALSE;
	if (GTK_IS_LABEL (widget))
		found = strstr (gtk_label_get_text (GTK_LABEL (widget)), text) != NULL;
	else if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && !found; child = child->next)
			found = shows (child->data, text);
		g_list_free (children);
	}
	return found;
}

static GtkWidget *find_button (GtkWidget *widget, const gchar *label)
{
	GtkWidget *button = NULL;
	if (GTK_IS_BUTTON (widget))
		button = shows (widget, label) ? widget : NULL;
	else if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && button == NULL; child = child->next)
			button = find_button (child->data, label);
		g_list_free (children);
	}
	return button;
}

static GtkWidget *current_dialog (void)
{
	GtkWidget *dialog = NULL;
	GList *windows = gtk_window_list_toplevels (), *window;
	for (window = windows; window != NULL; window = window->next)
		if (GTK_IS_DIALOG (window->data) && gtk_widget_get_mapped (window->data))
			dialog = window->data;
	g_list_free (windows);
	return dialog;
}

/* Also those which aren't shown (any more) */
static guint count_dialogs (void)
{
	guint count = 0;
	GList *windows = gtk_window_list_toplevels (), *window;
	for (window = windows; window != NULL; window = window->next)
		if (GTK_IS_DIALOG (window->data))
			count++;
	g_list_free (windows);
	return count;
}

static void send_event (GtkWidget *window, GdkEventType type)
{
	GdkEvent *event = gdk_event_new (type);
	event->any.window = g_object_ref (gtk_widget_get_window (window));
	if (type == GDK_KEY_PRESS)
	{
		event->key.keyval = gdk_keyval_from_name ("Escape");
#ifdef USE_GTK3_0
		GdkDeviceManager *manager = gdk_display_get_device_manager (gtk_widget_get_display (window));
		gdk_event_set_device (event, gdk_device_get_associated_device (gdk_device_manager_get_client_pointer (manager)));
#endif
	}
	gtk_main_do_event (event);
	gdk_event_free (event);
}

/* The dialogs may have a main loop of their own, or belong to another thread */
static gboolean finish_dialog (gpointer unused)
{
	GtkWidget *dialog = current_dialog ();
	if (dialog == NULL)
		return TRUE;
	CLOSEBGL
	if (!shows (dialog, expected))
		g_error ("no '%s' in the dialog '%s'", expected, gtk_window_get_title (GTK_WINDOW (dialog)));
	if (ending == ANSWER)
		gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_NO);
	else
		send_event (dialog, (ending == ESCAPE) ? GDK_KEY_PRESS : GDK_DELETE);
	OPENBGL
	finished++;
	return FALSE;
}

/* Show or hide hidden items twice, before finishing the dialog */
static gboolean toggle_hidden (gpointer unused)
{
	static guint clicks;
	GtkWidget *dialog = current_dialog ();
	if (dialog == NULL && clicks < 2)
		return TRUE;
	if (dialog == NULL)
	{
		clicks = 0;
		finished++;
		return FALSE;
	}
	CLOSEBGL
	if (clicks < 2)
	{
		GtkWidget *button = find_button (dialog, "Hidden");
		if (gtk_widget_is_sensitive (button))
		{
			gtk_button_clicked (GTK_BUTTON (button));
			clicks++;
		}
	}
	else
		gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_NO);
	OPENBGL
	return TRUE;
}

static gboolean task_active (void)
{
	gboolean active = FALSE;
	pthread_mutex_lock (&task_mutex);
	GList *member;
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

static void await_dialog (guint count)
{
	set_deadline ();
	while (finished < count || current_dialog () != NULL || task_active ())
		pump ();
}

static void select_item (void)
{
	GtkTreeModel *model = curr_view->model;
	GtkTreeIter iter;
	FileInfo *info;
	gboolean found = FALSE;
	gtk_tree_selection_unselect_all (curr_view->selection);
	g_assert_true (gtk_tree_model_get_iter_first (model, &iter));
	do
	{
		gtk_tree_model_get (model, &iter, FINFO, &info, -1);
		if (strcmp (info->filename, NAME) == 0)
		{
			gtk_tree_selection_select_iter (curr_view->selection, &iter);
			found = TRUE;
		}
	} while (gtk_tree_model_iter_next (model, &iter));
	g_assert_true (found);
}

static const struct
{
	const gchar *action, *plugin;
} dialogs[] =
{
	{"file.rename", NULL},
	{"file.copy_as", NULL},
	{"file.move_as", NULL},
	{"file.symlink_as", NULL},
	{"file.delete", NULL},
	{"file.permissions", NULL},
	{"file.owners", NULL},
	{"file.info", NULL},
	{"file.view", NULL},
	{"file.edit", NULL},
	{"file.clone", "e2p_clone"},
	{"file.timeset", "e2p_timeset"},
	{"file.crypt", "e2p_crypt"},
	{"file.acl", "optional/e2p_acl"},
};

static void check_items (Ending how)
{
	guint i;
	expected = NAME;
	ending = how;
	for (i = 0; i < G_N_ELEMENTS (dialogs); i++)
	{
		if (e2_action_get (dialogs[i].action) == NULL)
		{
			g_assert_nonnull (dialogs[i].plugin);
			continue;
		}
		guint count = finished + 1;
		g_print ("%s\n", dialogs[i].action);
		select_item ();
		g_timeout_add (50, finish_dialog, NULL);
		OPENBGL
		g_assert_true (e2_action_run_simple_from (dialogs[i].action, NULL, app.main_window));
		CLOSEBGL
		await_dialog (count);
	}
}

static void check_answer (void)
{
	check_items (ANSWER);
}

static void check_escape (void)
{
	check_items (ESCAPE);
}

static void check_close (void)
{
	check_items (CLOSE_WINDOW);
}

/* This doesn't wait for the end of the action */
static GtkWidget *open_dialog (const gchar *action)
{
	GtkWidget *dialog;
	OPENBGL
	g_assert_true (e2_action_run_simple_from (action, NULL, app.main_window));
	CLOSEBGL
	while ((dialog = current_dialog ()) == NULL)
		pump ();
	return dialog;
}

static gint compare_positions (gconstpointer a, gconstpointer b)
{
	GtkAllocation first, second;
	gtk_widget_get_allocation ((GtkWidget *) a, &first);
	gtk_widget_get_allocation ((GtkWidget *) b, &second);
	return (first.y != second.y) ? first.y - second.y : first.x - second.x;
}

/* From top to bottom, and from left to right in a row */
static GList *find_widgets (GtkWidget *widget, GType type)
{
	GList *found = NULL;
	if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
		found = g_list_prepend (NULL, widget);
	else if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL; child = child->next)
			found = g_list_concat (found, find_widgets (child->data, type));
		g_list_free (children);
	}
	return g_list_sort (found, compare_positions);
}

static gboolean is_printed (const gchar *message)
{
	GtkTextIter start, end;
	gtk_text_buffer_get_bounds (app.tab.buffer, &start, &end);
	gchar *text = gtk_text_buffer_get_text (app.tab.buffer, &start, &end, TRUE);
	gboolean found = strstr (text, message) != NULL;
	g_free (text);
	return found;
}

static void press (GtkWidget *dialog, const gchar *label)
{
	GtkWidget *button = find_button (dialog, label);
	g_assert_nonnull (button);
	gtk_button_clicked (GTK_BUTTON (button));
}

static void await_end (void)
{
	while (current_dialog () != NULL || task_active ())
		pump ();
}

/* The entries are those for the user and the group */
static GtkWidget *open_owners (GtkEntry *entries[2])
{
	select_item ();
	GtkWidget *dialog = open_dialog ("file.owners");
	GList *found = find_widgets (dialog, GTK_TYPE_ENTRY);
	g_assert_cmpuint (g_list_length (found), ==, 2);
	entries[0] = found->data;
	entries[1] = found->next->data;
	g_list_free (found);
	return dialog;
}

/* Only existing names, and numbers, are accepted for a user or group */
static void check_owners (void)
{
	const gchar *invalid[] = {"no such name", "", "1x", "-1", "+1", " 1", "4294967295", "4294967296"};
	const guint ids[] = {getuid (), getgid ()};
	guint i, j;
	for (i = 0; i < G_N_ELEMENTS (ids); i++)
	{
		GtkEntry *entries[2];
		GtkWidget *dialog = open_owners (entries);
		gchar *text = g_strdup (gtk_entry_get_text (entries[i]));
		for (j = 0; j < G_N_ELEMENTS (invalid); j++)
		{
			gchar *message = g_strdup_printf ("Unknown %s '%s'", (i == 0) ? "user" : "group", invalid[j]);
			gtk_entry_set_text (entries[i], invalid[j]);
			gtk_dialog_response (GTK_DIALOG (dialog), E2_RESPONSE_APPLY);
			while (!is_printed (message))
				pump ();
			g_free (message);
		}
		g_assert_true (current_dialog () == dialog);
		for (j = 0; j < 2; j++)
		{
			guint changes = g_atomic_int_get (&owner_changes);
			if (j == 1)
			{
				dialog = open_owners (entries);
				g_free (text);
				text = g_strdup_printf ("%u", ids[i]);
			}
			gtk_entry_set_text (entries[i], text);
			gtk_dialog_response (GTK_DIALOG (dialog), E2_RESPONSE_APPLY);
			await_end ();
			g_assert_cmpuint (g_atomic_int_get (&owner_changes), ==, changes + 1);
		}
		g_free (text);
	}
}

/* The rows are for the time of access, of modification, and of the inode */
static void enter_time (GtkWidget *dialog, guint row, const gchar *date, const gchar *time)
{
	GList *buttons = find_widgets (dialog, GTK_TYPE_CHECK_BUTTON);
	GList *entries = find_widgets (dialog, GTK_TYPE_ENTRY);
	g_assert_cmpuint (g_list_length (buttons), ==, 3);
	g_assert_cmpuint (g_list_length (entries), ==, 6);
	gtk_toggle_button_set_active (g_list_nth_data (buttons, row), TRUE);
	gtk_entry_set_text (g_list_nth_data (entries, 2 * row), date);
	gtk_entry_set_text (g_list_nth_data (entries, 2 * row + 1), time);
	g_list_free (buttons);
	g_list_free (entries);
}

/* A date which isn't valid can be corrected, and the change can be cancelled */
static void check_times (void)
{
	struct
	{
		const gchar *date, *time;
		struct tm changed;
	} times[] =
	{
		{"02/03/04", "05:06:07", {7, 6, 5, 3, 1, 104, .tm_isdst = -1}},
		{"", "10:11:12", {12, 11, 10, 3, 1, 104, .tm_isdst = -1}},
		{"08/09/05", "", {12, 11, 10, 9, 7, 105, .tm_isdst = -1}},
	};
	guint i;
	struct stat original, current;
	gchar *path = g_build_filename (curr_view->dir, NAME, NULL);
	if (e2_action_get ("file.timeset") == NULL)
		return;
	g_assert_cmpint (stat (path, &original), ==, 0);
	for (i = 0; i <= G_N_ELEMENTS (times); i++)
	{
		select_item ();
		GtkWidget *dialog = open_dialog ("file.timeset");
		gchar *invalid = g_strdup_printf ("invalid %u", i);
		enter_time (dialog, 1, invalid, "");
		press (dialog, "Commit");
		while (!is_printed (invalid))
			pump ();
		g_assert_true (current_dialog () == dialog);
		if (i < G_N_ELEMENTS (times))
		{
			enter_time (dialog, 1, times[i].date, times[i].time);
			press (dialog, "Commit");
		}
		/* the other thread may not yet be ready for this */
		else while (current_dialog () == dialog)
		{
			gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_NO);
			pump ();
		}
		await_end ();
		if (i < G_N_ELEMENTS (times))
			original.st_mtime = mktime (&times[i].changed);
		g_assert_cmpint (stat (path, &current), ==, 0);
		g_assert_cmpint (current.st_mtime, ==, original.st_mtime);
		g_assert_cmpint (current.st_atime, ==, original.st_atime);
		g_free (invalid);
	}

	/* nothing can be changed then */
	g_assert_cmpint (chmod (path, 0444), ==, 0);
	select_item ();
	gtk_dialog_response (GTK_DIALOG (open_dialog ("file.timeset")), GTK_RESPONSE_NO);
	await_end ();
	g_assert_cmpint (chmod (path, 0644), ==, 0);
	g_free (path);
}

static gboolean confirm (gpointer text)
{
	GtkWidget *dialog = current_dialog ();
	if (dialog == NULL || !shows (dialog, text))
		return TRUE;
	CLOSEBGL
	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_YES);
	OPENBGL
	return FALSE;
}

/* That needs another time of the system clock, for a moment */
static void check_inode_times (void)
{
	struct tm changed = {7, 6, 5, 3, 1, 104, .tm_isdst = -1};
	if (e2_action_get ("file.timeset") == NULL)
		return;
	select_item ();
	pretend_root = TRUE;
	GtkWidget *dialog = open_dialog ("file.timeset");
	enter_time (dialog, 2, "02/03/04", "05:06:07");
	g_timeout_add (50, confirm, "system clock");
	press (dialog, "Commit");
	await_end ();
	pretend_root = FALSE;
	g_assert_cmpuint (clock_changes, ==, 2);
	g_assert_cmpint (first_clock, ==, mktime (&changed) * G_USEC_PER_SEC);
	g_assert_cmpint (ABS (clock_offset - original_offset), <, G_USEC_PER_SEC / 2);
	clock_offset = 0;
}

/* E.g. for an item which can be written, but belongs to another user */
static void check_time_errors (void)
{
	const gint errors[] = {0, EPERM, EACCES};
	guint row;
	if (e2_action_get ("file.timeset") == NULL)
		return;
	for (row = 1; row < G_N_ELEMENTS (errors); row++)
	{
		select_item ();
		pretend_root = (row == 2);
		GtkWidget *dialog = open_dialog ("file.timeset");
		enter_time (dialog, row, "02/03/04", "05:06:07");
		if (pretend_root)
			g_timeout_add (50, confirm, "system clock");
		time_error = errors[row];
		press (dialog, "Commit");
		await_end ();
		time_error = 0;
		pretend_root = FALSE;
		gchar *path = g_build_filename (curr_view->dir, NAME, NULL);
		gchar *message = g_strdup_printf ("Cannot change times of %s - %s", path, g_strerror (errors[row]));
		g_assert_true (is_printed (message));
		g_free (message);
		g_free (path);
	}
}

/* The icon of a button changes */
static void check_buttons (void)
{
	const gchar *actions[] = {"pane.open", "pane.tree"};
	guint i;
	for (i = 0; i < G_N_ELEMENTS (actions); i++)
	{
		guint count = finished + 1;
		g_print ("%s\n", actions[i]);
		g_timeout_add (200, toggle_hidden, NULL);
		OPENBGL
		e2_action_run_simple_from (actions[i], NULL, app.main_window);
		CLOSEBGL
		await_dialog (count);
	}
}

static gboolean match_name (GtkTreeModel *model, GtkTreePath *path, GtkTreeIter *iter, gpointer data)
{
	const gchar **wanted = data;
	gchar *name;
	gtk_tree_model_get (model, iter, 0, &name, -1);
	if (g_strcmp0 (name, *wanted) == 0)
		*wanted = NULL;
	g_free (name);
	return *wanted == NULL;
}

static gboolean has_row (GtkTreeView *tree, const gchar *name)
{
	gtk_tree_model_foreach (gtk_tree_view_get_model (tree), match_name, &name);
	return name == NULL;
}

/* The directory tree can be used while another thread reads the directories */
static void check_tree (void)
{
	guint i, count = count_dialogs ();
	GtkWidget *dialog;
	g_atomic_int_set (&read_delay, 50000);
	for (i = 0; i < 3; i++)
	{
		dialog = open_dialog ("pane.tree");
		if (i == 0)
			press (dialog, "Hidden");
		if (i == 1)
			send_event (dialog, GDK_DELETE);
		else
			gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
		while (count_dialogs () > count)
			pump ();
	}
	g_atomic_int_set (&read_delay, 0);

	dialog = open_dialog ("pane.tree");
	GList *trees = find_widgets (dialog, GTK_TYPE_TREE_VIEW);
	GtkTreeView *tree = trees->data;
	g_list_free (trees);
	GtkTreeSelection *selection = gtk_tree_view_get_selection (tree);
	while (!gtk_tree_selection_get_selected (selection, NULL, NULL))
		pump ();
	g_assert_true (has_row (tree, "one"));
	g_assert_false (has_row (tree, ".hidden"));
	for (i = 0; i < 2; i++)
	{
		gtk_tree_selection_unselect_all (selection);
		press (dialog, "Hidden");
		g_assert_true (has_row (tree, "one"));
		g_assert_true (has_row (tree, ".hidden") == (i == 0));
	}
	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
	g_assert_cmpuint (count_dialogs (), ==, count);
}

/* Prompts in commands of the user */
static void check_prompts (void)
{
	const struct
	{
		const gchar *command, *prompt;
	} commands[] =
	{
		{"%{100%s & <more>?}", "100%s & <more>?"},
		{"%{(test)@100%s & <more>?}", "100%s & <more>?"},
		{"%{<b>100%s &amp; more</b>?}", "100%s & more?"},	/* valid markup */
	};
	guint i;
	for (i = 0; i < 3 * G_N_ELEMENTS (commands); i++)
	{
		guint count = finished + 1;
		expected = commands[i / 3].prompt;
		ending = i % 3;
		g_timeout_add (50, finish_dialog, NULL);
		g_assert_true (e2_utils_expand_macros ((gchar *) commands[i / 3].command, NULL) == GINT_TO_POINTER (1));
		await_dialog (count);
	}
}

/* Commands of the user with unusual macros, which don't need any answer */
static void check_macros (void)
{
	const gchar *commands[][2] =
	{
		{"100%", "100%"}, {"100%%", "100%"}, {"%", "%"}, {"a%zb%", "a%zb%"},
		/* nothing follows the first word of the former command */
		{"x%!*y", "xy"}, {"x%!:0y", "xpwdy"},
		{"%$pre$text%", "text%"}, {"%$a", NULL}, {"%{a", NULL}
	};
	/* the user is asked once only, and nothing is expanded after a refusal */
	const gchar *asking[] = {"%$pre$%{text}", "%$%{text}$%f", "%{text}%{more}"};
	guint i;
	g_assert_cmpint (e2_command_run ("pwd", E2_COMMAND_RANGE_DEFAULT, app.main_window
#ifdef E2_COMMANDQ
		, FALSE
#endif
		), ==, 0);
	for (i = 0; i < G_N_ELEMENTS (commands); i++)
	{
		gchar *text = e2_utils_expand_macros (commands[i][0], NULL);
		g_assert_cmpstr (text, ==, commands[i][1]);
		g_free (text);
	}
	for (i = 0; i < G_N_ELEMENTS (asking); i++)
	{
		guint count = finished + 1;
		expected = "text";
		ending = ESCAPE;
		g_timeout_add (50, finish_dialog, NULL);
		g_assert_true (e2_utils_expand_macros (asking[i], NULL) == GINT_TO_POINTER (1));
		await_dialog (count);
	}
}

/* Actions which are entered by the user may have any argument, and may be run for any widget */
static void check_arguments (void)
{
	const gchar *actions[][2] =
	{
		{"file.view_again", "'"}, {"file.edit_again", "''"}, {"file.open_with", "\""}, {"file.open_with1", "'"},
		{"file.copy", "\"\" "}, {"file.info", "'"}, {"toggle.on", NULL}, {"toggle.off", "unknown"},
		{"command.send", NULL}
	};
	guint i, count = count_dialogs ();
	for (i = 0; i < G_N_ELEMENTS (actions); i++)
	{
		OPENBGL
		gboolean done = e2_action_run_simple_from (actions[i][0], (gpointer) actions[i][1], app.main_window);
		CLOSEBGL
		if (done)
			g_error ("%s with argument '%s' was accepted", actions[i][0], actions[i][1]);
	}
	for (i = 0; i < 20; i++)
		pump ();
	g_assert_cmpuint (count_dialogs (), ==, count);
}

/* Labels from the user may have markup, but that isn't always valid */
static void check_labels (void)
{
	const struct
	{
		const gchar *label, *text;
	} labels[] =
	{
		{"R&D", "R&D"},
		{"1 < _2", "1 < 2"},
		{"<b>R</b> &amp; _D", "R & D"},
	};
	const gchar *icons[] = {NULL, STOCK_NAME_DIRECTORY};
	guint i, j;
	GtkWidget *menu = gtk_menu_new ();
	for (i = 0; i < G_N_ELEMENTS (labels); i++)
		for (j = 0; j < G_N_ELEMENTS (icons); j++)
		{
			const gchar *label = labels[i].label, *text = labels[i].text;
			g_assert_true (shows (e2_menu_add (menu, label, icons[j], NULL, NULL, NULL), text));
			GtkWidget *button = g_object_ref_sink (e2_button_get ("other", icons[j], NULL, NULL, NULL));
			g_assert_true (shows (button, "other"));
			e2_button_set_label (button, label);
			g_assert_true (shows (button, text));
			g_object_unref (button);
			button = g_object_ref_sink (e2_button_get (label, icons[j], NULL, NULL, NULL));
			g_assert_true (shows (button, text));
			g_object_unref (button);
		}
	gtk_widget_destroy (menu);
}

static void pump_for (guint count)
{
	while (count-- > 0)
		pump ();
}

/* Dialogs of plugins which aren't about an item */
static void check_plugins (void)
{
	const gchar *actions[] = {"command.detfind", "command.renext"};
	guint i;
	load_plugin ("e2p_find");
	load_plugin ("e2p_rename");
	for (i = 0; i < 3 * G_N_ELEMENTS (actions); i++)
	{
		set_deadline ();
		GtkWidget *dialog = open_dialog (actions[i / 3]);
		/* the folder chooser of GTK 3 adds places in the background, and
		 * complains if it's gone already */
		pump_for (30);
		gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
		await_end ();
	}
}

/* The dialog with a question about its data can't be closed before the answer */
static gboolean close_both (gpointer dialog)
{
	GList *windows = gtk_window_list_toplevels (), *window;
	GtkWidget *question = NULL;
	guint count = count_dialogs ();
	for (window = windows; window != NULL; window = window->next)
		if (window->data != dialog && GTK_IS_DIALOG (window->data) && gtk_widget_get_mapped (window->data))
			question = window->data;
	g_list_free (windows);
	if (question == NULL)
		return TRUE;
	CLOSEBGL
	send_event (dialog, GDK_DELETE);
	g_assert_cmpuint (count_dialogs (), ==, count);
	gtk_dialog_response (GTK_DIALOG (question), GTK_RESPONSE_NO);
	OPENBGL
	return FALSE;
}

static void set_dragged_row (GtkClipboard *clipboard, GtkSelectionData *data, guint info, gpointer model)
{
	GtkTreePath *path = gtk_tree_path_new_from_string ("0");
	g_assert_true (gtk_tree_set_row_drag_data (data, model, path));
	gtk_tree_path_free (path);
}

/* Whether the first row can be moved to a position */
static gboolean can_drop (GtkTreeStore *store, const gchar *position)
{
	GtkTargetEntry target = {"GTK_TREE_MODEL_ROW", 0, 0};
	GtkClipboard *clipboard = gtk_clipboard_get (GDK_SELECTION_CLIPBOARD);
	gtk_clipboard_set_with_data (clipboard, &target, 1, set_dragged_row, NULL, store);
	GtkSelectionData *data = gtk_clipboard_wait_for_contents (clipboard, gdk_atom_intern (target.target, FALSE));
	GtkTreePath *path = gtk_tree_path_new_from_string (position);
	gboolean possible = gtk_tree_drag_dest_row_drop_possible (GTK_TREE_DRAG_DEST (store), path, data);
	gtk_tree_path_free (path);
	gtk_selection_data_free (data);
	gtk_clipboard_clear (clipboard);
	return possible;
}

/* The checks for options are done for all trees */
static void check_drops (void)
{
	const gchar *names[] = {"bookmarks", "plugins", NULL};
	guint i, count = count_dialogs ();
	GtkWidget *dialog = open_dialog ("configure.application");
	for (i = 0; i < G_N_ELEMENTS (names); i++)
	{
		GtkTreeStore *store = gtk_tree_store_new (1, G_TYPE_STRING);
		GtkTreeIter iter, child;
		if (names[i] != NULL)
			g_object_set_data (G_OBJECT (store), "e2-option-set", e2_option_get_simple (names[i]));
		gtk_tree_store_append (store, &iter, NULL);
		gtk_tree_store_append (store, &child, &iter);
		gtk_tree_store_append (store, &iter, NULL);
		gtk_tree_store_append (store, &child, &iter);
		g_assert_true (can_drop (store, "2"));
		/* plugins aren't in a tree */
		g_assert_cmpint (can_drop (store, "1:0"), ==, i != 1);
		g_assert_false (can_drop (store, "0:0"));
		g_assert_false (can_drop (store, "0:1"));
		g_object_unref (store);
	}
	press (dialog, "Discard");
	while (count_dialogs () > count)
		pump ();
}

/* There's only one at a time, and discarding concerns only what isn't applied */
static void check_configuration (void)
{
	const gchar *actions[] = {"configure.bookmarks", "configure.plugins", "configure.application"};
	E2_OptionSet *set = e2_option_get_simple ("bookmarks");
	GtkTreeIter iter;
	guint i, j, count = count_dialogs ();
	gint rows = gtk_tree_model_iter_n_children (set->ex.tree.model, NULL);
	for (i = 0; i < G_N_ELEMENTS (actions); i++)
	{
		GtkWidget *dialog = open_dialog (actions[i]);
		for (j = 0; j < G_N_ELEMENTS (actions); j++)
		{
			OPENBGL
			e2_action_run_simple_from (actions[j], NULL, app.main_window);
			CLOSEBGL
			pump ();
			g_assert_cmpuint (count_dialogs (), ==, count + 1);
		}
		for (j = 0; j < 2; j++)
		{
			gtk_tree_store_insert_with_values (GTK_TREE_STORE (set->ex.tree.model), &iter, NULL, -1,
				0, "new", 1, "", 2, "", 3, "/", -1);
			if (j == 0)
				press (dialog, "Apply");
		}
		if (i == 2)
		{
			g_timeout_add (50, close_both, dialog);
			press (dialog, "Default");
			g_assert_cmpuint (count_dialogs (), ==, count + 1);
		}
		press (dialog, "Discard");
		while (count_dialogs () > count)
			pump ();
		/* the second one is for plugins only */
		rows += (i == 1) ? 2 : 1;
		g_assert_cmpint (gtk_tree_model_iter_n_children (set->ex.tree.model, NULL), ==, rows);
	}
}

static void add_category (GtkTreeStore *store, const gchar *name, const gchar *extension)
{
	GtkTreeIter category, node, row;
	gchar *command = g_strconcat ("run ", extension, NULL);
	gtk_tree_store_insert_with_values (store, &category, NULL, -1, 0, name, 1, "", 2, "", 3, "", -1);
	gtk_tree_store_insert_with_values (store, &node, &category, -1, 0, "", 1, _C(13), 2, "", 3, "", -1);
	gtk_tree_store_insert_with_values (store, &row, &node, -1, 0, "", 1, extension, 2, "", 3, "", -1);
	gtk_tree_store_insert_with_values (store, &node, &category, -1, 0, "", 1, _C(6), 2, "", 3, "", -1);
	gtk_tree_store_insert_with_values (store, &row, &node, -1, 0, "", 1, "Run", 2, command, 3, "", -1);
	g_free (command);
}

/* The name of each category, with all its extensions and commands */
static gboolean describe_row (GtkTreeModel *model, GtkTreePath *path, GtkTreeIter *iter, gpointer text)
{
	gchar *name, *label, *command;
	gint depth = gtk_tree_path_get_depth (path);
	gtk_tree_model_get (model, iter, 0, &name, 1, &label, 2, &command, -1);
	if (depth == 1)
		g_string_append_printf (text, "%s%s:", ((GString *) text)->len > 0 ? " " : "", name);
	else if (depth == 3)
		g_string_append_printf (text, "%s,", (command != NULL && *command != '\0') ? command : label);
	g_free (name);
	g_free (label);
	g_free (command);
	return FALSE;
}

static void move_pointer (GtkTreeView *view, gint row, gint offset)
{
	static int (*move) (Display *, int, int, int, unsigned long);
	GdkRectangle area;
	gint x, y, left, top;
	if (move == NULL)
		*(void **) &move = dlsym (dlopen ("libXtst.so.6", RTLD_NOW), "XTestFakeMotionEvent");
	GtkTreePath *path = gtk_tree_path_new_from_indices (row, -1);
	gtk_tree_view_get_cell_area (view, path, gtk_tree_view_get_column (view, 0), &area);
	gtk_tree_path_free (path);
	gtk_tree_view_convert_bin_window_to_widget_coords (view, area.x + 10, area.y + offset, &x, &y);
	gtk_widget_translate_coordinates (GTK_WIDGET (view), gtk_widget_get_toplevel (GTK_WIDGET (view)), x, y, &x, &y);
	gdk_window_get_origin (gtk_widget_get_window (gtk_widget_get_toplevel (GTK_WIDGET (view))), &left, &top);
	move (gdk_x11_get_default_xdisplay (), -1, left + x, top + y, 0);
}

static void press_button (gboolean down)
{
	static int (*press) (Display *, unsigned int, int, unsigned long);
	if (press == NULL)
		*(void **) &press = dlsym (dlopen ("libXtst.so.6", RTLD_NOW), "XTestFakeButtonEvent");
	press (gdk_x11_get_default_xdisplay (), 1, down, 0);
}

/* From one row to the lower border of another one */
static void drag_row (GtkTreeView *view, gint from, gint to)
{
	gint offset;
	move_pointer (view, from, 5);
	press_button (TRUE);
	pump_for (5);
	for (offset = 8; offset < 30; offset += 4)
	{
		move_pointer (view, from, offset);
		pump_for (3);
	}
	move_pointer (view, to, 12);
	pump_for (5);
	move_pointer (view, to + 1, -2);
	pump_for (10);
	press_button (FALSE);
	pump_for (30);
}

/* The shown extensions and commands belong to a category, wherever that is */
static void check_filetypes (void)
{
	const struct { gint row; const gchar *change, *button, *ending, *expected; } cases[] =
	{
		{0, "x", "Down", "Commit", "Second:b,run b, First:x,run a, Third:c,run c,"},
		{0, NULL, "Down", "Commit", "Second:b,run b, First:a,run a, Third:c,run c,"},
		{2, "x", "Up", "Commit", "First:a,run a, Third:x,run c, Second:b,run b,"},
		{0, "x", "Remove", "Commit", "Second:b,run b, Third:c,run c,"},
		{1, "x", "Remove", "Commit", "First:a,run a, Third:c,run c,"},
		{2, "x", "Remove", "Commit", "First:a,run a, Second:b,run b,"},
		{1, "x", "Add", "Commit", "First:a,run a, Second:x,run b, new: Third:c,run c,"},
		{1, "x", "Down", "Discard", "First:a,run a, Second:b,run b, Third:c,run c,"},
		/* the first one is dragged */
		{2, "x", NULL, "Commit", "Second:b,run b, First:a,run a, Third:x,run c,"},
	};
	guint i, count = count_dialogs ();
	for (i = 0; i < G_N_ELEMENTS (cases); i++)
	{
		E2_OptionSet *set = e2_option_get_simple ("filetypes");
		GtkTreeStore *store = GTK_TREE_STORE (set->ex.tree.model);
		gtk_tree_store_clear (store);
		add_category (store, "First", "a");
		add_category (store, "Second", "b");
		add_category (store, "Third", "c");
		e2_filetype_dialog_edit_create (NULL);
		pump ();
		GtkWidget *dialog = current_dialog ();
		GList *views = find_widgets (dialog, GTK_TYPE_TREE_VIEW);
		g_assert_cmpuint (g_list_length (views), ==, 3);
		GtkTreePath *path = gtk_tree_path_new_from_indices (cases[i].row, -1);
		gtk_tree_view_set_cursor (views->data, path, NULL, FALSE);
		gtk_tree_path_free (path);
		pump ();
		if (cases[i].change != NULL)
		{
			GtkTreeIter iter;
			GtkTreeModel *extensions = gtk_tree_view_get_model (views->next->data);
			g_assert_true (gtk_tree_model_get_iter_first (extensions, &iter));
			gtk_tree_store_set (GTK_TREE_STORE (extensions), &iter, 0, cases[i].change, -1);
		}
		if (cases[i].button != NULL)
			press (dialog, cases[i].button);
		else
			drag_row (views->data, 0, 1);
		pump ();
		press (dialog, cases[i].ending);
		while (count_dialogs () > count)
			pump ();
		g_list_free (views);
		GString *text = g_string_new (NULL);
		gtk_tree_model_foreach (set->ex.tree.model, describe_row, text);
		g_assert_cmpstr (text->str, ==, cases[i].expected);
		g_string_free (text, TRUE);
	}
}

static GtkEntry *directory_entry (GtkWidget *dialog)
{
	GList *entries = find_widgets (dialog, GTK_TYPE_ENTRY);
	g_assert_cmpuint (g_list_length (entries), ==, 1);
	GtkEntry *entry = entries->data;
	g_list_free (entries);
	return entry;
}

static void await_label (GtkWidget *dialog, const gchar *format, const gchar *path)
{
	gchar *text = g_strdup_printf (format, path);
	while (!shows (dialog, text))
		pump ();
	g_free (text);
}

/* Creation of directories, and what the dialog says and suggests */
static void check_directories (void)
{
	static const struct
	{
		const gchar *name, *next;
	} cases[] =
	{
		{"plain", "plain1"},
		{"a9b", "a10b"},
		{"x007", "x008"},
		{"day20261225123456", "day20261225123457"},
		{"trail/", "trail1"},
		{"sub/new1", "sub/new2"},
		{"sub 5/new", "sub 5/new1"},
		{"m\xc3\xbcll/m\xc3\xbcll/m\xc3\xbcll\xc2\xb2", "m\xc3\xbcll/m\xc3\xbcll/m\xc3\xbcll\xc2\xb2" "1"},
	};
	const gchar *test_dir = g_getenv ("E2_DIALOGS_TEST");
	gchar *first = g_build_filename (test_dir, "new <b>&", NULL);
	gchar *second = g_build_filename (test_dir, "two", NULL);
	gchar *locked = g_build_filename (first, "locked <i>&", NULL);
	g_assert_cmpint (mkdir (first, 0755), ==, 0);
	g_assert_cmpint (mkdir (locked, 0555), ==, 0);
	e2_pane_change_dir (curr_pane, first);
	GtkWidget *dialog = open_dialog ("command.mkdir");
	GtkEntry *entry = directory_entry (dialog);
	guint i;
	await_label (dialog, "%s", first);
	for (i = 0; i < G_N_ELEMENTS (cases); i++)
	{
		gchar *path = g_build_filename (first, cases[i].name, NULL);
		g_assert_false (g_file_test (path, G_FILE_TEST_EXISTS));
		gtk_entry_set_text (entry, cases[i].name);
		press (dialog, "Apply");
		g_assert_true (g_file_test (path, G_FILE_TEST_IS_DIR));
		g_assert_cmpstr (gtk_entry_get_text (entry), ==, cases[i].next);
		g_free (path);
	}
	if (getuid () != 0)
	{
		gchar *path = g_build_filename (locked, "x", NULL);
		gtk_entry_set_text (entry, path);
		await_label (dialog, "cannot write to '%s'", locked);
		g_free (path);
	}
	/* The directory of the active pane is followed */
	gtk_entry_set_text (entry, "x");
	e2_pane_change_dir (curr_pane, second);
	await_label (dialog, "%s", second);
	e2_pane_change_dir (curr_pane, first);
	await_label (dialog, "%s", first);
	e2_pane_activate_other ();
	await_label (dialog, "%s", second);
	e2_pane_activate_other ();
	await_label (dialog, "%s", first);
	/* Closing while directories are changed */
	for (i = 0; i < 20; i++)
	{
		e2_pane_change_dir (curr_pane, (i % 2 == 0) ? second : first);
		pump_for (i);
		press (dialog, "Cancel");
		await_end ();
		while (g_atomic_int_get (&curr_view->listcontrols.cd_working))
			pump ();
		dialog = open_dialog ("command.mkdir");
	}
	press (dialog, "Cancel");
	await_end ();
	chmod (locked, 0755);
	g_free (first);
	g_free (second);
	g_free (locked);
}

static gboolean count_bookmark (GtkTreeModel *model, GtkTreePath *path, GtkTreeIter *iter, gpointer data)
{
	gchar *directory;
	gtk_tree_model_get (model, iter, 3, &directory, -1);
	if (g_strcmp0 (directory, "/wanted") == 0)
		(*(guint *) data)++;
	g_free (directory);
	return FALSE;
}

/* Each bookmark for a directory is deleted, or is asked about once */
static void check_bookmarks (void)
{
	E2_OptionSet *set = e2_option_get ("bookmarks");
	guint i;
	for (i = 0; i < 3; i++)
	{
		void *wanted[] = {"mark", "", "", "/wanted"}, *other[] = {"parent", "", "", "/other"};
		GtkTreeIter parent, child;
		guint count = 0, before = count_dialogs ();
		e2_option_tree_add (set, &parent, NULL, FALSE, FALSE, 4, other);
		e2_option_tree_add (set, &child, &parent, FALSE, FALSE, 4, wanted);
		e2_option_tree_add (set, &child, NULL, FALSE, FALSE, 4, wanted);
		e2_option_tree_add (set, &parent, &child, FALSE, FALSE, 4, wanted);
		gtk_tree_model_foreach (set->ex.tree.model, count_bookmark, &count);
		g_assert_cmpuint (count, ==, 3);
		e2_option_bool_set ("bookmarks-confirm-delete", i > 0);
		e2_option_bool_set ("bookmarks-confirm-multi-delete", i > 0);
		OPENBGL
		e2_action_run_simple_from ("bookmark.delete", "/wanted", app.main_window);
		CLOSEBGL
		g_assert_cmpuint (count_dialogs (), ==, before + ((i > 0) ? 3 : 0));
		while (count_dialogs () > before)
		{
			GtkWidget *dialog = current_dialog ();
			if (dialog != NULL)
				gtk_dialog_response (GTK_DIALOG (dialog), (i == 1) ? GTK_RESPONSE_NO : GTK_RESPONSE_YES);
			pump ();
		}
		count = 0;
		gtk_tree_model_foreach (set->ex.tree.model, count_bookmark, &count);
		g_assert_cmpuint (count, ==, (i == 1) ? 3 : 0);
		if (i == 1)
		{
			e2_option_bool_set ("bookmarks-confirm-delete", FALSE);
			e2_option_bool_set ("bookmarks-confirm-multi-delete", FALSE);
			OPENBGL
			e2_action_run_simple_from ("bookmark.delete", "/wanted", app.main_window);
			CLOSEBGL
		}
	}
}

/* The latest entries are kept, and 0 is no limit */
static void check_history (void)
{
	const gint limits[] = {1, 2, 0};
	guint i, j;
	for (i = 0; i < G_N_ELEMENTS (limits); i++)
	{
		GtkWidget *combo = g_object_ref_sink (e2_combobox_get (NULL, NULL, NULL,
			E2_COMBOBOX_HAS_ENTRY));
		const gchar *texts[] = {"first", "second", "third", "fourth"};
		for (j = 0; j < G_N_ELEMENTS (texts); j++)
			e2_combobox_prepend_history (combo, texts[j], limits[i], FALSE);
		GtkTreeModel *model = gtk_combo_box_get_model (GTK_COMBO_BOX (combo));
		GtkTreeIter iter;
		gchar *text;
		g_assert_cmpint (gtk_tree_model_iter_n_children (model, NULL), ==,
			(limits[i] > 0) ? limits[i] : (gint) G_N_ELEMENTS (texts));
		g_assert_true (gtk_tree_model_get_iter_first (model, &iter));
		gtk_tree_model_get (model, &iter, 0, &text, -1);
		g_assert_cmpstr (text, ==, "fourth");
		g_free (text);
		g_object_unref (combo);
	}
}

/* An action is run a bit later than its item in a menu was chosen */
static void check_chosen_items (void)
{
	const gchar *actions[] = {"output.clear", "bookmark.delete"};
	guint i;
	for (i = 0; i < G_N_ELEMENTS (actions); i++)
	{
		gint64 end = g_get_monotonic_time () + 100000;
		GtkWidget *menu = e2_menu_get ();
		GtkWidget *item = e2_menu_add (menu, "item", NULL, NULL, NULL, NULL);
		g_object_set_data_full (G_OBJECT (item), "e2-actruntime",
			e2_action_pack_runtime (e2_action_get (actions[i]), g_strdup ("/none"), g_free),
			(GDestroyNotify) e2_action_free_runtime);
		g_signal_connect (item, "activate", G_CALLBACK (e2_menu_action_activated_cb2), NULL);
		gtk_menu_item_activate (GTK_MENU_ITEM (item));
		gtk_widget_destroy (menu);
		while (g_get_monotonic_time () < end)
			pump ();
	}
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"names in dialogs", check_answer},
	{"cancelled dialogs", check_escape},
	{"closed dialogs", check_close},
	{"owners of items", check_owners},
	{"times of items", check_times},
	{"inode times of items", check_inode_times},
	{"errors for times of items", check_time_errors},
	{"buttons in dialogs", check_buttons},
	{"directory tree", check_tree},
	{"prompts in commands", check_prompts},
	{"macros in commands", check_macros},
	{"arguments of actions", check_arguments},
	{"labels from the user", check_labels},
	{"dialogs of plugins", check_plugins},
	{"configuration dialogs", check_configuration},
	{"moved rows", check_drops},
	{"categories of filetypes", check_filetypes},
	{"new directories", check_directories},
	{"bookmarks", check_bookmarks},
	{"history of entries", check_history},
	{"chosen items of menus", check_chosen_items},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| g_atomic_int_get (&curr_view->listcontrols.cd_working)
		|| g_atomic_int_get (&curr_view->listcontrols.refresh_working))
		return TRUE;
	/* part of a name, to run only the matching checks */
	const gchar *wanted = g_getenv ("E2_DIALOGS_CHECK");
	CLOSEBGL
	started = TRUE;
	guint i;
	for (i = 0; i < G_N_ELEMENTS (dialogs); i++)
		if (dialogs[i].plugin != NULL)
			load_plugin (dialogs[i].plugin);
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
	{
		if (wanted != NULL && strstr (checks[i].name, wanted) == NULL)
			continue;
		set_deadline ();
		checks[i].run ();
		g_print ("%s: passed\n", checks[i].name);
	}
	g_print ("dialog checks passed\n");
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
