/* Starting, stopping and ending of the threads which perform tasks */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_command.h"
#include "e2_filestore.h"
#include "e2_task.h"
#include <string.h>
#include <unistd.h>

extern pthread_mutex_t task_mutex;
extern volatile gint cfg_refresh_refcount;

static gint64 deadline;

/* Expects BGL closed, like all functions here except those for tasks */
static void pump (void)
{
	while (gtk_events_pending ())
		gtk_main_iteration ();
	OPENBGL
	g_usleep (1000);
	CLOSEBGL
}

#define WAIT_FOR(condition) do { \
	deadline = g_get_monotonic_time () + 8 * G_TIME_SPAN_SECOND; \
	while (!(condition)) \
	{ \
		if (g_get_monotonic_time () > deadline) \
			g_error ("line %d: timeout: %s", __LINE__, #condition); \
		pump (); \
	} } while (0)

static void pump_for (guint milliseconds)
{
	gint64 end = g_get_monotonic_time () + milliseconds * 1000;
	while (g_get_monotonic_time () < end)
		pump ();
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

static gint calls, active, results, go;

static gboolean quick_task (E2_ActionTaskData *qed)
{
	g_assert_cmpint (g_atomic_int_add (&active, 1), ==, 0);
	/* the tasks are performed in the order of their creation */
	g_assert_cmpint (atoi ((const gchar *) qed->rt_data), ==, g_atomic_int_get (&calls));
	g_assert_cmpint (*qed->status, ==, E2_TASK_RUNNING);
	g_atomic_int_add (&calls, 1);
	g_atomic_int_add (&active, -1);
	return TRUE;
}

/* A task which often waits, also with BGL closed */
static gboolean busy_task (E2_ActionTaskData *qed)
{
	e2_filestore_disable_refresh ();
	g_atomic_int_add (&calls, 1);
	while (!g_atomic_int_get (&go))
	{
		CLOSEBGL
		gtk_widget_queue_draw (app.main_window);
		usleep (2000);
		OPENBGL
		usleep (100);
	}
	e2_filestore_enable_refresh ();
	return TRUE;
}

static void finished (gboolean result)
{
	g_atomic_int_add (&results, (result) ? 1 : 100);
}

static E2_TaskRuntime *add (gboolean (*func) (E2_ActionTaskData *), const gchar *data, gboolean immediate)
{
	E2_ActionRuntime art = { e2_action_get ("file.copy"), (gchar *) data, NULL };
	g_assert_nonnull (art.action);
	g_assert_true (e2_task_run_task_custom (E2_TASK_COPY, &art, app.main_window, func, finished,
		g_strdup ("/"), g_strdup ("/"), g_ptr_array_new (), immediate));
	return g_list_last (app.taskhistory)->data;
}

static E2_TaskStatus get_status (E2_TaskRuntime *rt)
{
	pthread_mutex_lock (&task_mutex);
	E2_TaskStatus status = rt->status;
	pthread_mutex_unlock (&task_mutex);
	return status;
}

static void check_queue (void)
{
	guint i, j, count = 0;
	gchar number[16];
	for (i = 0; i < 400; i++)
	{
		/* several at once, and others just when the queue becomes empty */
		for (j = 0; j < 1 + (i % 50 == 0) * 20; j++)
		{
			g_snprintf (number, sizeof (number), "%u", count++);
			add (quick_task, number, FALSE);
		}
		deadline = g_get_monotonic_time () + 8 * G_TIME_SPAN_SECOND;
		while (g_atomic_int_get (&calls) < count)
		{
			if (g_get_monotonic_time () > deadline)
				g_error ("only %d of %u tasks were performed", g_atomic_int_get (&calls), count);
			OPENBGL
			g_main_context_iteration (NULL, FALSE);
			CLOSEBGL
		}
	}
	WAIT_FOR (g_atomic_int_get (&results) == count);
	WAIT_FOR (get_status (g_list_last (app.taskhistory)->data) == E2_TASK_COMPLETED);
	check_lock ();
}

static GtkWidget *find_question (void)
{
	GList *windows = gtk_window_list_toplevels (), *item;
	GtkWidget *found = NULL;
	for (item = windows; item != NULL; item = item->next)
	{
		const gchar *title = gtk_window_get_title (GTK_WINDOW (item->data));
		if (GTK_IS_DIALOG (item->data) && gtk_widget_get_visible (item->data)
			&& title != NULL && strstr (title, "file.copy") != NULL)
			found = item->data;
	}
	g_list_free (windows);
	return found;
}

static void respond (gint response)
{
	WAIT_FOR (find_question () != NULL);
	gtk_dialog_response (GTK_DIALOG (find_question ()), response);
	g_assert_null (find_question ());
}

static void check_stopping (void)
{
	guint i;
	for (i = 0; i < 3; i++)
	{
		gint refcount = g_atomic_int_get (&cfg_refresh_refcount);
		g_atomic_int_set (&calls, 0);
		g_atomic_int_set (&results, 0);
		E2_TaskRuntime *rt = add (busy_task, "x", FALSE);
		E2_TaskRuntime *next = add (quick_task, "1", FALSE);
		respond (GTK_RESPONSE_NO);
		WAIT_FOR (get_status (next) == E2_TASK_COMPLETED);
		WAIT_FOR (g_atomic_int_get (&results) == 101);
		g_assert_cmpint (get_status (rt), ==, E2_TASK_INCOMPLETE);
		g_assert_false (rt->ex.action.result);
		g_assert_true (next->ex.action.result);
		WAIT_FOR (g_atomic_int_get (&cfg_refresh_refcount) == refcount);
		check_lock ();
	}
}

static void check_waiting (void)
{
	E2_TaskRuntime *rt = add (busy_task, "x", FALSE);
	respond (GTK_RESPONSE_YES);
	/* the question is repeated, and vanishes at the end of the task */
	WAIT_FOR (find_question () != NULL);
	g_atomic_int_set (&go, 1);
	WAIT_FOR (get_status (rt) == E2_TASK_COMPLETED && find_question () == NULL);
	WAIT_FOR (g_atomic_int_get (&results) == 1);
	/* it isn't repeated if the user doesn't like that */
	g_atomic_int_set (&go, 0);
	rt = add (busy_task, "x", FALSE);
	respond (E2_RESPONSE_USER1);
	pump_for (2500);
	g_assert_null (find_question ());
	g_assert_cmpint (get_status (rt), ==, E2_TASK_RUNNING);
	g_atomic_int_set (&go, 1);
	WAIT_FOR (g_atomic_int_get (&results) == 2);
	pump_for (1500);
	g_assert_null (find_question ());
	check_lock ();
}

/* Pending tasks are forgotten, also if they are about to be started */
static void check_clearing (void)
{
	guint i;
	for (i = 0; i < 20; i++)
	{
		add (quick_task, "0", (i % 2) != 0);
		add (quick_task, "0", FALSE);
		g_assert_true (e2_command_clear_pending (NULL, NULL));
		pump_for (20);
	}
	g_assert_cmpint (g_atomic_int_get (&calls), ==, 0);
	E2_TaskRuntime *rt = add (busy_task, "x", FALSE);
	WAIT_FOR (get_status (rt) == E2_TASK_RUNNING);
	add (quick_task, "0", FALSE);
	pump_for (50);
	g_assert_true (e2_command_clear_pending (NULL, NULL));
	g_atomic_int_set (&go, 1);
	WAIT_FOR (get_status (rt) == E2_TASK_COMPLETED);
	pump_for (100);
	g_assert_cmpint (g_atomic_int_get (&calls), ==, 1);
}

/* The program must end although these don't */
static void check_quitting (void)
{
	E2_TaskRuntime *one = add (busy_task, "x", FALSE);
	E2_TaskRuntime *two = add (busy_task, "x", TRUE);
	add (busy_task, "x", FALSE);
	WAIT_FOR (get_status (one) == E2_TASK_RUNNING && get_status (two) == E2_TASK_RUNNING);
	pump_for (50);
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"queue", check_queue},
	{"stopping", check_stopping},
	{"waiting", check_waiting},
	{"clearing", check_clearing},
	{"quitting", check_quitting},	/* must be the last one */
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL)
		return TRUE;
	guint i;
	const gchar *only = g_getenv ("E2_TASK_QUEUE_CHECK");
	CLOSEBGL
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
		if (only == NULL || !strcmp (checks[i].name, only))
		{
			g_atomic_int_set (&calls, 0);
			g_atomic_int_set (&results, 0);
			g_atomic_int_set (&go, 0);
			checks[i].run ();
			g_print ("%s: checked\n", checks[i].name);
		}
	OPENBGL
	g_print ("task queue checks passed\n");
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
