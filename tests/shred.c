/* The plugin which overwrites the contents of items before they are deleted */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_fileview.h"
#include "e2_filestore.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
#include "e2_task.h"
#include <signal.h>
#include <string.h>
#include <sys/wait.h>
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

static void configure (void)
{
	GtkTreeStore *store = GTK_TREE_STORE (e2_option_get_simple ("plugins")->ex.tree.model);
	gtk_tree_store_clear (store);
	gtk_tree_store_insert_with_values (store, NULL, NULL, -1,
		LOAD_COL, TRUE, MENU_COL, TRUE, LABEL_COL, "", ICON_COL, "", TIP_COL, "",
		FILE_COL, "e2p_shred.so", PATH_COL, g_getenv ("E2_PLUGINS_DIR"), SIG_COL, "shred", -1);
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
	CHECK (g_spawn_sync (g_getenv ("E2_SHRED_TEST"), arguments, NULL, G_SPAWN_SEARCH_PATH,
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

/* Shred everything in the pane, wait for the end */
static void shred (void)
{
	guint i;
	refresh ();
	GtkTreeSelection *selection = curr_view->selection;
	gtk_tree_selection_select_all (selection);
	OPENBGL
	e2_action_run_simple_from ("file.shred", NULL, app.main_window);
	CLOSEBGL
	for (i = 0; i < 50; i++)
		pump ();
	WAIT_FOR (task_done ());
	refresh ();
	check_lock ();
}

/* Another name of a file shows what has been done with its content. That's
 * replaced by the ones of programs, so the text must be one which they don't
 * contain. */
static void check_files (void)
{
	current = "files";
	run ("cd one; : > empty; echo e2-hidden-text > 'small %s'; for i in $(seq 100000); do echo e2-hidden-text; done > large; "
		"echo e2-hidden-text > read-only; for i in empty 'small %s' large read-only; do ln \"$i\" ../two; done; "
		"stat -c %s large > ../size; chmod 444 read-only");
	shred ();
	run ("test -z \"$(ls -A one)\"; cd two; ls | wc -l | grep -qx 5; if grep -l e2-hidden-text *; then exit 1; fi; "
		"test ! -s empty; test $(stat -c %s large) -ge $(cat ../size); test -s read-only; rm -f *; echo > start");
}

static void check_directories (void)
{
	current = "directories";
	run ("cd one; mkdir -p a/b/c 'a/%d' closed; echo e2-hidden-text > a/b/c/1; echo e2-hidden-text > 'a/%d/2'; echo e2-hidden-text > closed/3; "
		"ln a/b/c/1 a/%d/2 closed/3 ../two; mkfifo a/fifo; chmod 555 closed; "
		"echo kept > ../two/target; chmod 640 ../two/target; touch -d @1000000 ../two/target; mkdir ../two/dir; "
		"echo kept > ../two/dir/file; ln -s $E2_SHRED_TEST/two/target $E2_SHRED_TEST/two/dir a/b; ln -s ../two/target .; ln -s nothing broken");
	shred ();
	run ("test -z \"$(ls -A one)\"; cd two; if grep -l e2-hidden-text 1 2 3; then exit 1; fi; grep -q kept target; grep -q kept dir/file; "
		"stat -c '%a %Y' target | grep -qx '640 1000000'; rm -rf 1 2 3 target dir");
}

/* Items which can't be overwritten aren't deleted. That's so for running programs. */
static void check_failure (void)
{
	current = "failure";
	GPid pid;
	run ("cd one; mkdir -p a/b; cp \"$(command -v sleep)\" a/b/program; echo e2-hidden-text > a/b/1; echo e2-hidden-text > a/z; ln a/b/1 a/z ../two");
	gchar *program = g_build_filename (g_getenv ("E2_SHRED_TEST"), "one", "a", "b", "program", NULL);
	gchar *arguments[] = {program, "60", NULL};
	CHECK (g_spawn_async (NULL, arguments, NULL, G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, NULL));
	shred ();
	run ("cmp one/a/b/program \"$(command -v sleep)\"; test \"$(find one | sort | tr '\\n' ' ')\" = 'one one/a one/a/b one/a/b/program '; "
		"cd two; if grep -l e2-hidden-text 1 z; then exit 1; fi; rm 1 z");
	kill (pid, SIGKILL);
	waitpid (pid, NULL, 0);
	shred ();
	run ("test -z \"$(ls -A one)\"");
	g_free (program);
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"files", check_files},
	{"directories", check_directories},
	{"failure", check_failure},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (&app.pane1.view) || busy (&app.pane2.view))
		return TRUE;
	guint i;
	const gchar *only = g_getenv ("E2_SHRED_CHECK");
	CLOSEBGL
	configure ();
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
		if (only == NULL || !strcmp (checks[i].name, only))
		{
			checks[i].run ();
			g_print ("%s: checked\n", checks[i].name);
		}
	OPENBGL
	g_print ("shred checks passed\n");
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
