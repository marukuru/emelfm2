/* The rename plugin: new names from patterns, and the course of the renaming */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_dialog.h"
#include "e2_filestore.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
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

static void configure (void)
{
	GtkTreeStore *store = GTK_TREE_STORE (e2_option_get_simple ("plugins")->ex.tree.model);
	gtk_tree_store_clear (store);
	gtk_tree_store_insert_with_values (store, NULL, NULL, -1,
		LOAD_COL, TRUE, MENU_COL, TRUE, LABEL_COL, "", ICON_COL, "", TIP_COL, "",
		FILE_COL, "e2p_rename.so", PATH_COL, g_getenv ("E2_PLUGINS_DIR"), SIG_COL, "rename", -1);
	e2_plugins_update_configured ();
}

static GtkWidget *find_widget (GtkWidget *widget, const gchar *text, GType type)
{
	GtkWidget *found = NULL;
	if (GTK_IS_LABEL (widget) && (g_str_has_suffix (text, "*") ?
		!strncmp (gtk_label_get_text (GTK_LABEL (widget)), text, strlen (text) - 1):
		!strcmp (gtk_label_get_text (GTK_LABEL (widget)), text)))
		found = (type == GTK_TYPE_LABEL) ? widget : gtk_widget_get_ancestor (widget, type);
	else if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && found == NULL; child = child->next)
			found = find_widget (child->data, text, type);
		g_list_free (children);
	}
	return found;
}

/* The visible dialog which contains a text */
static GtkWidget *find_dialog (const gchar *text)
{
	GList *windows = gtk_window_list_toplevels (), *item;
	GtkWidget *found = NULL;
	for (item = windows; item != NULL && found == NULL; item = item->next)
		if (GTK_IS_DIALOG (item->data) && gtk_widget_get_visible (item->data)
			&& find_widget (item->data, text, GTK_TYPE_LABEL) != NULL)
			found = item->data;
	g_list_free (windows);
	return found;
}

#define MAIN "Search for items:"

static GtkWidget *get_button (const gchar *dialog, const gchar *text)
{
	GtkWidget *found = find_dialog (dialog);
	return (found != NULL) ? find_widget (found, text, GTK_TYPE_BUTTON) : NULL;
}

static void collect_entries (GtkWidget *widget, gpointer entries)
{
	if (GTK_IS_ENTRY (widget))
		g_ptr_array_add (entries, widget);
	else if (GTK_IS_CONTAINER (widget))
		gtk_container_foreach (GTK_CONTAINER (widget), collect_entries, entries);
}

/* 0 = directory, 1 = current name, 2 = new name */
static GtkEntry *get_entry (guint index)
{
	GPtrArray *entries = g_ptr_array_new ();
	collect_entries (find_dialog (MAIN), entries);
	GtkEntry *entry = GTK_ENTRY (entries->pdata[entries->len - 3 + index]);
	g_ptr_array_free (entries, TRUE);
	return entry;
}

static void set_option (const gchar *text, gboolean state)
{
	GtkWidget *button = get_button (MAIN, text);
	CHECK (GTK_IS_TOGGLE_BUTTON (button));
	gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (button), state);
}

static void open_dialog (void)
{
	if (find_dialog (MAIN) == NULL)
	{
		OPENBGL
		e2_action_run_simple_from ("command.renext", NULL, app.main_window);
		CLOSEBGL
		WAIT_FOR (find_dialog (MAIN) != NULL && gtk_widget_get_mapped (find_dialog (MAIN)));
		pump ();
	}
}

static void close_dialog (void)
{
	if (find_dialog (MAIN) != NULL)
		gtk_dialog_response (GTK_DIALOG (find_dialog (MAIN)), GTK_RESPONSE_CLOSE);
	WAIT_FOR (find_dialog (MAIN) == NULL);
}

static gboolean is_idle (void)
{
	return find_dialog (MAIN) == NULL
		|| gtk_widget_get_sensitive (get_button (MAIN, "Rename"));
}

static gchar *root (const gchar *name)
{
	return g_build_filename (g_getenv ("E2_RENAME_TEST"), name, NULL);
}

/* Names separated by |, those which end with / are directories */
static gchar *make_files (const gchar *name, const gchar *files)
{
	gchar *directory = root (name), **names = g_strsplit (files, "|", -1), **file;
	CHECK (g_mkdir (directory, 0755) == 0);
	for (file = names; *file != NULL; file++)
	{
		gchar *path = g_build_filename (directory, *file, NULL);
		if (g_str_has_suffix (*file, "/"))
			CHECK (g_mkdir (path, 0755) == 0);
		else
			CHECK (g_file_set_contents (path, *file, -1, NULL));
		g_free (path);
	}
	g_strfreev (names);
	return directory;
}

static void list_files (const gchar *directory, const gchar *prefix, GPtrArray *names)
{
	const gchar *name;
	GDir *dir = g_dir_open (directory, 0, NULL);
	while ((name = g_dir_read_name (dir)) != NULL)
	{
		gchar *path = g_build_filename (directory, name, NULL);
		if (g_file_test (path, G_FILE_TEST_IS_DIR))
		{
			gchar *below = g_strconcat (prefix, name, "/", NULL);
			g_ptr_array_add (names, g_strdup (below));
			list_files (path, below, names);
			g_free (below);
		}
		else
			g_ptr_array_add (names, g_strconcat (prefix, name, NULL));
		g_free (path);
	}
	g_dir_close (dir);
}

static gint compare (gconstpointer a, gconstpointer b)
{
	return strcmp (*(const gchar **) a, *(const gchar **) b);
}

static gchar *get_files (const gchar *directory)
{
	GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
	list_files (directory, "", names);
	g_ptr_array_sort (names, compare);
	g_ptr_array_add (names, NULL);
	gchar *joined = g_strjoinv ("|", (gchar **) names->pdata);
	g_ptr_array_free (names, TRUE);
	return joined;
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

enum { WILD = 1, REGEX = 2, UPPER = 4, LOWER = 8, RECURSE = 16, CONFIRM = 32 };

static void set_options (const gchar *directory, guint options, const gchar *old, const gchar *new)
{
	open_dialog ();
	set_option ("in directory", TRUE);
	set_option ("Recurse subdirectories", (options & RECURSE) != 0);
	set_option ((options & REGEX) ? "Match regular expression" : "Match exact/wildcard", TRUE);
	set_option ("New name is upper case", (options & UPPER) != 0);
	set_option ("New name is lower case", (options & LOWER) != 0);
	set_option ("New name is like this:", new != NULL);
	set_option ("Confirm before each rename", (options & CONFIRM) != 0);
	gtk_entry_set_text (get_entry (0), directory);
	gtk_entry_set_text (get_entry (1), old);
	if (new != NULL)
		gtk_entry_set_text (get_entry (2), new);
}

static void start (void)
{
	gtk_button_clicked (GTK_BUTTON (get_button (MAIN, "Rename")));
	pump ();
}

/* Several differences are reported at once */
static gboolean wrong;

static void expect_files (const gchar *directory, const gchar *expected)
{
	gchar *files = get_files (directory);
	if (strcmp (files, expected))
	{
		gchar *shown = g_strescape (files, NULL);
		g_printerr ("%s: \"%s\" instead of \"%s\"\n", current, shown, expected);
		g_free (shown);
		wrong = TRUE;
	}
	g_free (files);
}

typedef struct
{
	const gchar *files, *old, *new, *expected;
	guint options;
} Case;

static void run_cases (const Case *cases, guint count)
{
	guint i;
	for (i = 0; i < count; i++)
	{
		gchar *directory = make_files ("case", cases[i].files);
		current = g_strdup_printf ("\"%s\" -> \"%s\"", cases[i].old, cases[i].new);
		set_options (directory, cases[i].options, cases[i].old, cases[i].new);
		start ();
		WAIT_FOR (is_idle ());
		expect_files (directory, cases[i].expected);
		check_lock ();
		gchar *command[] = {"rm", "-rf", "--", directory, NULL};
		CHECK (g_spawn_sync (NULL, command, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, NULL));
		g_free (directory);
	}
	close_dialog ();
	if (wrong)
		g_error ("wrong names");
}

static void check_wildcards (void)
{
	static const Case cases[] =
	{
		{"a.txt|b.txt|c.c", "*.txt", "*.bak", "a.bak|b.bak|c.c", WILD},
		{"a.txt|b.txt", "a.txt", "new", "b.txt|new", WILD},
		{"12-34-56", "*-*", "*_*", "12-34_56", WILD},
		{"abc", "?b?", "?-?", "a-c", WILD},
		{"abc", "a*", "x\\0", "xabc", WILD},
		/* special characters of regular expressions */
		{"a (1)+b.txt", "a (1)+*.txt", "x*.txt", "xb.txt", WILD},
		{"a$^{2}|b", "a$^{2}|?", "?", "a$^{2}|b", WILD},
		{"a$^{2}", "?$^{*}", "?*", "a2", WILD},
		{"b1|c2|d1", "[bc]*", "x*", "d1|x1|x2", WILD},
		{"b1", "[!c]?", "?", "1", WILD},
		{"a*b|acb", "a\\*?", "x?", "acb|xb", WILD},
		/* the pattern is for the whole name */
		{"aab", "a*", "*", "ab", WILD},
		/* a different number of wildcards */
		{"a.txt", "*.txt", "*-*.bak", "a-.bak", WILD},
		{"a-b", "*-*", "*", "a", WILD},
		{"a.txt", "a.txt", "x*", "x", WILD},
		/* case */
		{"aB.Txt", "*", NULL, "AB.TXT", WILD | UPPER},
		{"aB.Txt", "*", NULL, "ab.txt", WILD | LOWER},
		{"aB.Txt", "*.*", "*-X", "ab-x", WILD | LOWER},
		{"\303\204b", "\303\204*", "\303\226*", "\303\226b", WILD},
		{"\303\204b", "?b", "?c", "\303\204c", WILD},
	};
	run_cases (cases, G_N_ELEMENTS (cases));
}

static void check_expressions (void)
{
	static const Case cases[] =
	{
		{"a-b", "(.*)-(.*)", "\\1_\\2", "a_b", REGEX},
		{"a-b", "(.*)-(.*)", "\\2_\\1", "b_a", REGEX},
		{"a-b", "(.*)-(.*)", "x\\2", "xb", REGEX},
		{"a-b", "(.*)-(.*)", "\\1\\1", "aa", REGEX},
		{"a-b", "(.*)-(.*)", "\\g{2}+\\g{1}", "b+a", REGEX},
		{"a-b", "(.*)-(.*)", "\\g{-1}+\\g{-2}", "b+a", REGEX},
		{"a-b", "(.*)-(.*)", "\\12", "a2", REGEX},
		{"a-b", ".*", "x\\0y", "xa-by", REGEX},
		{"a-b", "(.*)-(.*)", "\\1.\\0", "a.a-b", REGEX},
		{"a-b", "(.*)-(.*)", "\\\\\\1", "\\a", REGEX},
		{"a-b", "(.*)-(.*)", "new", "new", REGEX},
		{"ab|ba", "^a(.*)", "x\\1", "ba|xb", REGEX},
		{"ab|ba", "(.*)a$", "\\1x", "ab|bx", REGEX},
		{"ab", "(a)(x)?(b)", "\\3\\2\\1", "ba", REGEX},
	};
	run_cases (cases, G_N_ELEMENTS (cases));
}

/* Nothing is changed, and nothing is asked */
static void check_impossible (void)
{
	static const Case cases[] =
	{
		{"a|b/", "a", "\\0", "a|b/", WILD},
		{"a|b/", "a", "*", "a|b/", WILD},
		{"a|b/", "a", ".", "a|b/", WILD},
		{"a|b/", "a", "..", "a|b/", WILD},
		{"a|b/", "a", "b/", "a|b/", WILD},
		{"a|b/", "(a)", "x\\2", "a|b/", REGEX},
		{"a|b/", "(a)", "x\\g{-2}", "a|b/", REGEX},
		{"a|b/", "(a)", "x\\g{1", "a|b/", REGEX},
		{"a|b/", "(a", "x", "a|b/", REGEX},
		{"a|b/", "(a)(b)?", "\\2", "a|b/", REGEX},
		/* that's possible, like with the ordinary renaming */
		{"a|b/", "a", "b/x", "b/|b/x", WILD},
	};
	run_cases (cases, G_N_ELEMENTS (cases));
}

static void check_counters (void)
{
	static const Case cases[] =
	{
		{"a", "a", "x%c", "x1", WILD},
		{"a|b|c", "*", "x%c5,3", "x005|x006|x007", WILD},
		{"a", "*", "*-%c", "a-1", WILD},
		{"a", "*", "\\0-%c10", "a-10", WILD},
		{"a", "*", "%c3-%c4,2-%c-%c", "3-04-1-1", WILD},
		{"a", "(.*)", "\\1-%c7", "a-7", REGEX},
		/* only in the pattern, not in the current name */
		{"a%c", "*", "*-%c7", "a%c-7", WILD},
		{"a", "*", "*\\%c", "a%c", WILD},
	};
	run_cases (cases, G_N_ELEMENTS (cases));
}

static void check_directories (void)
{
	static const Case cases[] =
	{
		{"ax/|ax/ay|ax/az/|ax/az/ab", "a*", "b*", "bx/|bx/by|bx/bz/|bx/bz/bb", WILD | RECURSE},
		{"ax/|ax/ay|az", "a*", "b*", "bx/|bx/ay|bz", WILD},
	};
	run_cases (cases, G_N_ELEMENTS (cases));
}

/* The confirmation dialog, for a certain item */
#define QUESTION "Rename\n*"

static void answer (const gchar *text)
{
	WAIT_FOR (get_button (QUESTION, text) != NULL);
	gtk_button_clicked (GTK_BUTTON (get_button (QUESTION, text)));
	pump ();
}

static guint count_changed (const gchar *directory)
{
	gchar *files = get_files (directory), **names = g_strsplit (files, "|", -1), **name;
	guint count = 0;
	for (name = names; *name != NULL; name++)
		if (g_str_has_suffix (*name, ".bak"))
			count++;
	g_strfreev (names);
	g_free (files);
	return count;
}

static void close_window (GtkWidget *dialog)
{
	GdkEvent *event = gdk_event_new (GDK_DELETE);
	event->any.window = g_object_ref (gtk_widget_get_window (dialog));
	gtk_main_do_event (event);
	gdk_event_free (event);
}

/* Questions, stopping and closing */
static void check_course (void)
{
	guint i;
	gchar *directory = make_files ("course", "1.txt|2.txt|3.txt|4.txt|5.txt|6.txt|<b>&amp;.TXT");
	current = "answers";
	set_options (directory, WILD | CONFIRM, "*.txt", "*.bak");
	start ();
	answer ("Rename");
	WAIT_FOR (count_changed (directory) == 1);
	CHECK (!gtk_widget_get_sensitive (get_button (MAIN, "Rename")));
	answer ("Omit");
	WAIT_FOR (count_changed (directory) == 1);
	answer ("Cancel");
	WAIT_FOR (is_idle ());
	CHECK (count_changed (directory) == 1);

	current = "stop";
	start ();
	answer ("Rename");
	/* the former question might still be there */
	WAIT_FOR (count_changed (directory) == 2);
	WAIT_FOR (find_dialog (QUESTION) != NULL);
	gtk_button_clicked (GTK_BUTTON (get_button (MAIN, "Stop")));
	WAIT_FOR (is_idle ());
	CHECK (find_dialog (QUESTION) == NULL && find_dialog (MAIN) != NULL);
	CHECK (count_changed (directory) == 2);

	current = "Return key in an entry";
	g_signal_emit_by_name (get_entry (1), "activate");
	WAIT_FOR (find_dialog (QUESTION) != NULL);
	/* once more, while it's working */
	g_signal_emit_by_name (get_entry (1), "activate");
	close_window (find_dialog (QUESTION));
	WAIT_FOR (is_idle ());
	CHECK (count_changed (directory) == 2 && find_dialog (MAIN) != NULL);

	current = "help";
	gtk_button_clicked (GTK_BUTTON (get_button (MAIN, "Help")));
	for (i = 0; i < 50; i++)
		pump ();
	CHECK (find_dialog (MAIN) != NULL);

	current = "special name";
	set_options (directory, WILD | CONFIRM, "*.TXT", "*.x");
	start ();
	WAIT_FOR (find_dialog (QUESTION) != NULL);
	CHECK (find_widget (find_dialog (QUESTION), "Rename\n<b>&amp;.TXT\nto\n<b>&amp;.x\nin *", GTK_TYPE_LABEL) != NULL);
	answer ("Cancel");
	WAIT_FOR (is_idle ());

	current = "closing";
	set_options (directory, WILD | CONFIRM, "*.txt", "*.bak");
	start ();
	WAIT_FOR (find_dialog (QUESTION) != NULL);
	close_window (find_dialog (MAIN));
	WAIT_FOR (find_dialog (MAIN) == NULL);
	CHECK (find_dialog (QUESTION) == NULL);
	CHECK (count_changed (directory) == 2);

	current = "closing at once";
	set_options (directory, WILD, "*.txt", "*.bak");
	gtk_button_clicked (GTK_BUTTON (get_button (MAIN, "Rename")));
	gtk_dialog_response (GTK_DIALOG (find_dialog (MAIN)), GTK_RESPONSE_CLOSE);
	WAIT_FOR (find_dialog (MAIN) == NULL);
	CHECK (count_changed (directory) == 2);

	current = "Escape key";
	open_dialog ();
	gtk_dialog_response (GTK_DIALOG (find_dialog (MAIN)), E2_RESPONSE_NOTOALL);
	WAIT_FOR (find_dialog (MAIN) == NULL);
	check_lock ();
	g_free (directory);
}

/* The options of one dialog don't matter for another one */
static void check_two_dialogs (void)
{
	guint i;
	gchar *directory = make_files ("two dialogs", "a/|a/1.txt|2.txt");
	GtkWidget *dialogs[2];
	current = "two dialogs";
	for (i = 0; i < 2; i++)
	{
		set_options (directory, WILD, "*.txt", "*.bak");
		dialogs[i] = find_dialog (MAIN);
		gtk_widget_hide (dialogs[i]);
	}
	for (i = 0; i < 2; i++)
		gtk_widget_show (dialogs[i]);
	for (i = 0; i < 2; i++)
	{
		WAIT_FOR (gtk_widget_get_mapped (dialogs[i]));
		gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (find_widget (dialogs[i],
			"Recurse subdirectories", GTK_TYPE_BUTTON)), TRUE);
	}
	gtk_widget_hide (dialogs[1]);
	start ();
	WAIT_FOR (is_idle ());
	expect_files (directory, "2.bak|a/|a/1.bak");
	CHECK (!wrong);
	close_dialog ();
	gtk_widget_show (dialogs[1]);
	close_dialog ();
	g_free (directory);
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"course", check_course},
	{"two dialogs", check_two_dialogs},
	{"wildcards", check_wildcards},
	{"expressions", check_expressions},
	{"counters", check_counters},
	{"impossible", check_impossible},
	{"directories", check_directories},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (&app.pane1.view) || busy (&app.pane2.view))
		return TRUE;
	guint i;
	const gchar *only = g_getenv ("E2_RENAME_CHECK");
	CLOSEBGL
	configure ();
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
		if (only == NULL || !strcmp (checks[i].name, only))
		{
			checks[i].run ();
			g_print ("%s: checked\n", checks[i].name);
		}
	OPENBGL
	g_print ("rename checks passed\n");
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
