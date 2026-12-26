/* Copying, moving, linking and renaming of the selected items by the user */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_fileview.h"
#include "e2_filestore.h"
#include "e2_option.h"
#include "e2_task.h"
#include <string.h>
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

static void run (const gchar *command)
{
	gint status = -1;
	gchar *arguments[] = {"sh", "-ec", (gchar *) command, NULL};
	CHECK (g_spawn_sync (g_getenv ("E2_FILE_TASKS_TEST"), arguments, NULL, G_SPAWN_SEARCH_PATH,
		NULL, NULL, NULL, NULL, &status, NULL));
	if (status != 0)
		fail (__LINE__, command, current);
}

static void refresh (void)
{
	OPENBGL
	e2_action_run_simple_from ("panes.refresh", NULL, app.main_window);
	CLOSEBGL
	guint i;
	for (i = 0; i < 100; i++)
		pump ();
	WAIT_FOR (!busy (&app.pane1.view) && !busy (&app.pane2.view));
}

static gboolean task_done (void)
{
	GList *item;
	gboolean done = TRUE;
	pthread_mutex_lock (&task_mutex);
	for (item = app.taskhistory; item != NULL; item = item->next)
		if (((E2_TaskRuntime *) item->data)->status <= E2_TASK_RUNNING)
			done = FALSE;
	pthread_mutex_unlock (&task_mutex);
	return done;
}

static GtkWidget *find_child (GtkWidget *widget, GType type)
{
	if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
		return widget;
	GtkWidget *found = NULL;
	if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *item;
		for (item = children; item != NULL && found == NULL; item = item->next)
			found = find_child (item->data, type);
		g_list_free (children);
	}
	return found;
}

/* Answer the question which is shown now, if any. NAME is for an entry, and
 * everything else is accepted. */
static guint answer (const gchar *name)
{
	GList *windows = gtk_window_list_toplevels (), *item;
	GtkWidget *dialog = NULL;
	for (item = windows; item != NULL; item = item->next)
		if (GTK_IS_DIALOG (item->data) && gtk_widget_get_visible (item->data)
			&& g_object_get_data (item->data, "answered") == NULL)
			dialog = item->data;
	g_list_free (windows);
	if (dialog == NULL)
		return 0;
	GtkWidget *entry = find_child (dialog, GTK_TYPE_ENTRY);
	if (entry != NULL)
		gtk_entry_set_text (GTK_ENTRY (entry), name);
	/* it's closed later by the thread of the task */
	g_object_set_data (G_OBJECT (dialog), "answered", dialog);
	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_YES);
	pump ();
	return 1;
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
			gtk_tree_selection_select_iter (curr_view->selection, &iter);
			return;
		}
	}
	fail (__LINE__, "select_name", name);
}

/* Perform the task with ITEM in the directory ONE, while the other pane has TWO.
 * Returns the no. of questions */
static guint perform (const gchar *action, const gchar *one, const gchar *item,
	const gchar *two, const gchar *name)
{
	guint i, questions = 0;
	const gchar *root = g_getenv ("E2_FILE_TASKS_TEST");
	gchar *paths[2] = { g_strconcat (root, "/", one, "/", NULL), g_strconcat (root, "/", two, "/", NULL) };
	current = action;
	OPENBGL
	e2_pane_change_dir_literal (curr_pane, paths[0]);
	e2_pane_change_dir_literal (other_pane, paths[1]);
	CLOSEBGL
	WAIT_FOR (!busy (curr_view) && !busy (other_view)
		&& !strcmp (curr_view->dir, paths[0]) && !strcmp (other_view->dir, paths[1]));
	refresh ();
	select_name (item);
	OPENBGL
	e2_action_run_simple_from (action, NULL, app.main_window);
	CLOSEBGL
	for (i = 0; i < 20; i++)
		pump ();
	deadline = g_get_monotonic_time () + 8 * G_TIME_SPAN_SECOND;
	while (!task_done ())
	{
		if (g_get_monotonic_time () > deadline)
			fail (__LINE__, "task_done ()", action);
		questions += answer (name);
		pump ();
	}
	g_free (paths[0]);
	g_free (paths[1]);
	check_lock ();
	return questions;
}

/* Both panes show the same directory, but that has different paths */
static void check_same_directory (void)
{
	run ("mkdir one/dir; echo text > one/file; ln -s one alias");
	perform ("file.symlink", "one", "file", "alias", NULL);
	run ("test ! -L one/file; grep -qx text one/file");
	perform ("file.symlink", "one", "dir", "alias", NULL);
	run ("test ! -L one/dir; test -d one/dir");
	perform ("file.symlink_as", "one", "file", "alias", "file");
	run ("test ! -L one/file; grep -qx text one/file");
	perform ("file.symlink_as", "one", "file", "alias", "link");
	run ("test -L one/link; grep -qx text one/link");
	perform ("file.copy", "one", "file", "alias", NULL);
	perform ("file.move", "one", "file", "alias", NULL);
	perform ("file.move", "one", "dir", "alias", NULL);
	run ("grep -qx text one/file; test -d one/dir; test $(ls -A one | wc -l) = 3");
}

/* A directory can't be put into itself */
static void check_circles (void)
{
	run ("mkdir -p one/dir/sub/deep; echo text > one/dir/sub/file; ln -s one/dir/sub alias; ln -s dir one/link");
	perform ("file.copy", "one", "dir", "one/dir/sub", NULL);
	perform ("file.copy", "one", "dir", "alias", NULL);
	perform ("file.move", "one", "dir", "alias", NULL);
	perform ("file.copy_as", "one", "dir", "alias/deep", "other");
	perform ("file.copy_as", "one", "dir", "one", "dir/sub/other");
	run ("test $(find one | wc -l) = 6");
	/* but its neighbour isn't in that, and a link can be put anywhere */
	perform ("file.copy_as", "one", "dir", "one", "dir2");
	run ("test -f one/dir2/sub/file");
	perform ("file.copy", "one", "link", "one/dir/sub", NULL);
	run ("test -L one/dir/sub/link");
	perform ("file.move", "one", "link", "alias/deep", NULL);
	run ("test -L one/dir/sub/deep/link; test ! -e one/link");
	perform ("file.copy", "one/dir", "sub", "one", NULL);
	run ("test -f one/sub/file");
}

/* Names which differ only by case, are different ones here */
static void check_renaming (void)
{
	run ("echo 1 > one/abc; echo 2 > one/ABC; echo 3 > one/def");
	g_assert_cmpuint (perform ("file.rename", "one", "abc", "two", "ABC"), ==, 2);
	run ("test ! -e one/abc; grep -qx 1 one/ABC");
	g_assert_cmpuint (perform ("file.rename", "one", "ABC", "two", "abc"), ==, 1);
	run ("test ! -e one/ABC; grep -qx 1 one/abc");
	perform ("file.rename", "one", "def", "two", "    ");
	perform ("file.rename", "one", "def", "two", "   xyz xyz xyz");
	run ("grep -qx 3 'one/xyz xyz xyz'; test $(ls -A one | wc -l) = 2");
	/* impossible names */
	perform ("file.rename", "one", "abc", "two", "..");
	perform ("file.copy_as", "one", "abc", "two", ".");
	perform ("file.move_as", "one", "abc", "two", "..");
	run ("grep -qx 1 one/abc; test $(ls -A one | wc -l) = 2; test $(ls -A two | wc -l) = 0");
}

/* Items in the trash have a file with their former place */
static void check_trash (void)
{
	run ("rm -rf \"$HOME/.local/share/Trash/files/\"* \"$HOME/.local/share/Trash/info/\"*; mkdir one/dir; "
		"echo 1 > 'one/dir/a b'; echo 2 > 'one/a b'; echo 3 > \"one/$(printf '50%%\\303\\244\\nx')\"");
	perform ("file.trash", "one", "a b", "two", NULL);
	perform ("file.trash", "one", "dir", "two", NULL);
	perform ("file.trash", "one", "50%\303\244\nx", "two", NULL);
	run ("test -z \"$(ls -A one)\"; cd \"$HOME/.local/share/Trash\"; grep -qx 2 'files/a b'; "
		"test $(ls -q info | wc -l) = 3; grep -qx \"Path=$E2_FILE_TASKS_TEST/one/a%20b\" 'info/a b.trashinfo'; "
		"grep -qx \"Path=$E2_FILE_TASKS_TEST/one/50%25%C3%A4%0Ax\" info/50*; grep -qx 'DeletionDate=20..-..-..T..:..:..' 'info/a b.trashinfo'");
	/* an item in the trashed directory has the same name */
	perform ("file.delete", "home/.local/share/Trash/files/dir", "a b", "two", NULL);
	run ("cd \"$HOME/.local/share/Trash\"; test ! -e 'files/dir/a b'; test -f 'info/a b.trashinfo'");
	perform ("file.rename", "home/.local/share/Trash/files", "a b", "two", "c");
	run ("cd \"$HOME/.local/share/Trash\"; test -f files/c; test -f info/c.trashinfo; test ! -e 'info/a b.trashinfo'");
	perform ("file.move", "home/.local/share/Trash/files", "c", "two", NULL);
	run ("test -f two/c; test ! -e \"$HOME/.local/share/Trash/info/c.trashinfo\"");
	perform ("file.move", "two", "c", "home/.local/share/Trash/files", NULL);
	run ("grep -qx \"Path=$E2_FILE_TASKS_TEST/two/c\" \"$HOME/.local/share/Trash/info/c.trashinfo\"");
	perform ("file.delete", "home/.local/share/Trash/files", "c", "two", NULL);
	run ("test ! -e \"$HOME/.local/share/Trash/info/c.trashinfo\"");
}

/* All texts of the labels in the widget */
static void get_texts (GtkWidget *widget, GString *text)
{
	if (GTK_IS_LABEL (widget))
		g_string_append_printf (text, "%s|", gtk_label_get_text (GTK_LABEL (widget)));
	else if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *item;
		for (item = children; item != NULL; item = item->next)
			get_texts (item->data, text);
		g_list_free (children);
	}
}

/* The information about ITEM has to contain the text */
static void expect_information (const gchar *dir, const gchar *item, const gchar *expected, const gchar *unexpected)
{
	GList *windows, *member;
	GtkWidget *dialog = NULL;
	current = item;
	gchar *path = g_strconcat (g_getenv ("E2_FILE_TASKS_TEST"), "/", dir, "/", NULL);
	OPENBGL
	e2_pane_change_dir_literal (curr_pane, path);
	CLOSEBGL
	WAIT_FOR (!busy (curr_view) && !strcmp (curr_view->dir, path));
	refresh ();
	select_name (item);
	OPENBGL
	e2_action_run_simple_from ("file.info", NULL, app.main_window);
	CLOSEBGL
	/* a link is resolved according to its own place */
	e2_pane_activate_other ();
	deadline = g_get_monotonic_time () + 8 * G_TIME_SPAN_SECOND;
	GString *text = g_string_new (NULL);
	do
	{
		pump ();
		if (g_get_monotonic_time () > deadline)
			g_error ("%s: \"%s\" isn't in \"%s\"", item, expected, text->str);
		windows = gtk_window_list_toplevels ();
		dialog = NULL;
		for (member = windows; member != NULL; member = member->next)
			if (GTK_IS_DIALOG (member->data) && gtk_widget_get_visible (member->data))
				dialog = member->data;
		g_list_free (windows);
		g_string_truncate (text, 0);
		if (dialog != NULL)
			get_texts (dialog, text);
	} while (strstr (text->str, expected) == NULL);
	if (unexpected != NULL && strstr (text->str, unexpected) != NULL)
		g_error ("%s: \"%s\" is in \"%s\"", item, unexpected, text->str);
	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
	WAIT_FOR (task_done ());
	e2_pane_activate_other ();
	g_string_free (text, TRUE);
	g_free (path);
	check_lock ();
}

static void check_information (void)
{
	run ("cd one; mkdir -p dir/sub empty; echo text > dir/file; ln -s ../file dir/sub/link; ln -s ./link dir/sub/chain; "
		"ln -s file dir/sub/missing; ln -s self dir/sub/self; ln -s .././sub/../file dir/sub/dots; echo > single");
	expect_information ("one", "dir", "containing 2 item(s)", NULL);
	expect_information ("one", "empty", "empty", "containing");
	expect_information ("one/dir/sub", "link", "to ../file", "missing");
	expect_information ("one/dir/sub", "dots", "to .././sub/../file", "missing");
	expect_information ("one/dir/sub", "chain", "and ultimately to ../file", "missing");
	expect_information ("one/dir/sub", "missing", "(which is missing)", NULL);
	expect_information ("one/dir/sub", "self", "(which is itself)", NULL);
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"same directory", check_same_directory},
	{"circles", check_circles},
	{"renaming", check_renaming},
	{"trash", check_trash},
	{"information", check_information},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (&app.pane1.view) || busy (&app.pane2.view))
		return TRUE;
	guint i;
	const gchar *only = g_getenv ("E2_FILE_TASKS_CHECK");
	CLOSEBGL
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
		if (only == NULL || !strcmp (checks[i].name, only))
		{
			run ("rm -rf one two alias; mkdir one two");
			checks[i].run ();
			g_print ("%s: checked\n", checks[i].name);
		}
	OPENBGL
	g_print ("file task checks passed\n");
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
