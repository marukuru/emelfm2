/* The plugin which selects the items that are the same in the other pane */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_fileview.h"
#include "e2_filestore.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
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

static void configure (void)
{
	GtkTreeStore *store = GTK_TREE_STORE (e2_option_get_simple ("plugins")->ex.tree.model);
	gtk_tree_store_clear (store);
	gtk_tree_store_insert_with_values (store, NULL, NULL, -1,
		LOAD_COL, TRUE, MENU_COL, TRUE, LABEL_COL, "", ICON_COL, "", TIP_COL, "",
		FILE_COL, "e2p_dircmp.so", PATH_COL, g_getenv ("E2_PLUGINS_DIR"), SIG_COL, "dircmp", -1);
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

static void run (const gchar *command)
{
	gint status = -1;
	gchar *arguments[] = {"sh", "-ec", (gchar *) command, NULL};
	CHECK (g_spawn_sync (g_getenv ("E2_COMPARE_TEST"), arguments, NULL, G_SPAWN_SEARCH_PATH,
		NULL, NULL, NULL, NULL, &status, NULL));
	if (status != 0)
		fail (__LINE__, command, current);
}

static gint compare (gconstpointer a, gconstpointer b)
{
	return strcmp (*(const gchar **) a, *(const gchar **) b);
}

/* The sorted names of the selected items */
static gchar *get_selected (void)
{
	GList *selected = e2_fileview_get_selected_local (curr_view, FALSE), *item;
	GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
	for (item = selected; item != NULL; item = item->next)
		g_ptr_array_add (names, g_strdup (((FileInfo *) item->data)->filename));
	g_list_free (selected);
	g_ptr_array_sort (names, compare);
	g_ptr_array_add (names, NULL);
	gchar *joined = g_strjoinv ("|", (gchar **) names->pdata);
	g_ptr_array_free (names, TRUE);
	return joined;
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

static void expect_selected (const gchar *expected)
{
	guint i;
	gchar *selected = NULL;
	OPENBGL
	e2_action_run_simple_from ("panes.compare", NULL, app.main_window);
	CLOSEBGL
	deadline = g_get_monotonic_time () + 8 * G_TIME_SPAN_SECOND;
	do
	{
		g_free (selected);
		pump ();
		selected = get_selected ();
	} while (strcmp (selected, expected) && g_get_monotonic_time () < deadline);
	/* nothing is added later */
	for (i = 0; i < 50; i++)
		pump ();
	g_free (selected);
	selected = get_selected ();
	if (strcmp (selected, expected))
		g_error ("%s: \"%s\" instead of \"%s\"", current, selected, expected);
	g_free (selected);
	check_lock ();
}

static void check_files (void)
{
	run ("for d in one two; do cd $E2_COMPARE_TEST/$d; echo same > same; echo $d > different; echo $d$d > size-$d; "
		": > empty; ln -s same link; ln -s $d other-link; mkfifo fifo; head -c 100000 /dev/zero > big; "
		"head -c 100000 /dev/zero > big-different; done; "
		"echo x >> ../one/big-different; echo y >> ../two/big-different; echo secret | tee ../one/unreadable > unreadable; "
		"chmod 0 unreadable; mkdir ../one/kind; : > kind; echo longer >> ../two/different; echo more > \"../one/x%s\"; "
		"cp ../one/x%s .");
	refresh ();
	current = "files";
	expect_selected ((getuid () == 0) ? "big|empty|fifo|link|same|unreadable|x%s" : "big|empty|fifo|link|same|x%s");
	/* a selection made before is replaced */
	current = "changed file";
	run ("echo changed > two/same");
	expect_selected ("big|empty|fifo|link|x%s");
	run ("chmod -R u+rw one two; find one two -mindepth 1 ! -name start -delete");
}

static void check_directories (void)
{
	run ("for d in one two; do cd $E2_COMPARE_TEST/$d; mkdir -p equal/a/b deep/a/b deep/c more/a empty none/x; "
		"echo 1 > equal/a/b/1; echo 2 > equal/a/2; echo 1 > deep/a/b/1; echo 1 > deep/c/1; echo 1 > more/a/1; done; "
		"echo 2 > deep/a/b/1; echo 1 > more/a/2; rmdir none/x; ln -s a none/x; mkdir linked; ln -s linked ../one/linked");
	refresh ();
	current = "directories";
	expect_selected ("empty|equal");
	run ("chmod -R u+rw one two; find one two -mindepth 1 ! -name start -delete");
}

/* Nothing is selected in a directory which has been opened during the comparison */
static void check_change (void)
{
	guint i;
	run ("mkdir one/sub; for d in one two; do for i in $(seq 200); do head -c 20000 /dev/zero > $d/$i; done; done; "
		"cp one/1 one/2 one/sub");
	refresh ();
	current = "changed directory";
	OPENBGL
	e2_action_run_simple_from ("panes.compare", NULL, app.main_window);
	CLOSEBGL
	gchar *path = g_build_filename (g_getenv ("E2_COMPARE_TEST"), "one", "sub", NULL);
	OPENBGL
	e2_pane_change_dir_literal (NULL, path);
	CLOSEBGL
	for (i = 0; i < 300; i++)
		pump ();
	WAIT_FOR (!busy (&app.pane1.view) && strstr (curr_view->dir, "/sub") != NULL);
	gchar *selected = get_selected ();
	g_assert_cmpstr (selected, ==, "");
	g_free (selected);
	g_free (path);
	check_lock ();
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"files", check_files},
	{"directories", check_directories},
	{"change", check_change},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (&app.pane1.view) || busy (&app.pane2.view))
		return TRUE;
	guint i;
	const gchar *only = g_getenv ("E2_COMPARE_CHECK");
	CLOSEBGL
	configure ();
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
		if (only == NULL || !strcmp (checks[i].name, only))
		{
			checks[i].run ();
			g_print ("%s: checked\n", checks[i].name);
		}
	OPENBGL
	g_print ("compare checks passed\n");
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
