/* Toolbars are created with buttons of any style, also if some of their data are missing. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_option.h"
#include "e2_toolbar.h"
#include <string.h>

static gint64 deadline;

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

static void check_toggle (gchar *key, E2_ToggleData *data, guint *count)
{
	GList *member;
	for (member = data->boxes; member != NULL; member = member->next)
	{
		E2_ToggleBox *box = member->data;
		g_assert_true (gtk_widget_get_visible (box->true_content) == data->current_state);
		g_assert_true (gtk_widget_get_visible (box->false_content) != data->current_state);
		gchar *tip = gtk_widget_get_tooltip_text (gtk_bin_get_child (GTK_BIN (box->tool)));
		const gchar *expected = !box->tipped ? NULL : data->current_state ? box->true_tip : box->false_tip;
		if (expected != NULL && *expected == '\0')
			expected = NULL;
		if (tip != NULL && *tip == '\0')
		{
			g_free (tip);
			tip = NULL;
		}
		g_assert_cmpstr (tip, ==, expected);
		g_free (tip);
		(*count)++;
	}
}

static guint check_toggles (void)
{
	guint count = 0;
	g_hash_table_foreach (toggles_hash, (GHFunc) check_toggle, &count);
	return count;
}

static void swap_toggle (gchar *key, E2_ToggleData *data, gpointer unused)
{
	e2_toolbar_button_toggle_custom (key);
}

static void check_styles (void)
{
	guint style, count = check_toggles ();
	/* 3 for each of the file panes and 5 for the command bar, see the runner */
	g_assert_cmpuint (count, ==, 11);
	for (style = 0; style < 5; style++)
	{
		guint i;
		for (i = 0; i < E2_BAR_COUNT; i++)
		{
			e2_option_sel_set_direct (app.bars[i]->rt->style, style);
			e2_option_bool_set_direct (app.bars[i]->rt->tooltips, style % 2 == 0);
		}
		e2_toolbar_recreate_all ();
		for (i = 0; i < 2; i++)
		{
			g_assert_cmpuint (check_toggles (), ==, count);
			g_hash_table_foreach (toggles_hash, (GHFunc) swap_toggle, NULL);
			pump ();
			g_assert_cmpuint (check_toggles (), ==, count);
			/* the state is kept */
			e2_toolbar_recreate_all ();
		}
	}
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"styles of toggle buttons", check_styles},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| g_atomic_int_get (&curr_view->listcontrols.cd_working)
		|| g_atomic_int_get (&curr_view->listcontrols.refresh_working))
		return TRUE;
	/* part of a name, to run only the matching checks */
	const gchar *wanted = g_getenv ("E2_TOOLBARS_CHECK");
	guint i;
	CLOSEBGL
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
	{
		if (wanted != NULL && strstr (checks[i].name, wanted) == NULL)
			continue;
		deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
		checks[i].run ();
		g_print ("%s: passed\n", checks[i].name);
	}
	g_print ("toolbar checks passed\n");
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
