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

static guint runs;
static const gchar *argument;

static gboolean recreate_bars (gpointer from, E2_ActionRuntime *art)
{
	e2_toolbar_recreate_all ();
	g_assert_cmpstr (art->data, ==, argument);
	runs++;
	return TRUE;
}

static void send_click (GtkWidget *button, GdkEventType type)
{
	gboolean handled;
	GdkEvent *event = gdk_event_new (type);
	event->button.window = g_object_ref (gtk_widget_get_window (button));
	event->button.button = 1;
#ifdef USE_GTK3_0
	GdkDevice *device = gdk_seat_get_pointer (gdk_display_get_default_seat (gtk_widget_get_display (button)));
	gdk_event_set_device (event, device);
#else
	event->button.device = gdk_device_get_core_pointer ();
#endif
	g_signal_emit_by_name (button, (type == GDK_BUTTON_PRESS) ? "button-press-event" : "button-release-event",
		event, &handled);
	gdk_event_free (event);
}

/* An action may destroy the button which it belongs to */
static void check_destroyed_button (void)
{
	E2_Action action = {g_strdup ("test.recreate"), recreate_bars, TRUE, E2_ACTION_TYPE_ITEM, 0, NULL, NULL};
	e2_action_register (&action);
	E2_OptionSet *set = e2_option_get ("commandbar");
	guint i;
	for (i = 0; i < 4; i++)
	{
		GtkTreeIter iter;
		argument = (i % 2 == 0) ? "argument" : "";
		void *row[] = {"Test", "", "", "test.recreate", (void *) argument};
		runs = 0;
		e2_option_tree_add (set, &iter, NULL, FALSE, TRUE, 5, row);
		e2_toolbar_recreate_all ();
		GList *last = g_list_last (app.bars[E2_BAR_COMMAND]->rt->bar_items_list);
		GtkWidget *button = gtk_bin_get_child (GTK_BIN (last->data));
		if (i < 2)
			gtk_widget_mnemonic_activate (button, FALSE);
		else
		{
			send_click (button, GDK_BUTTON_PRESS);
			send_click (button, GDK_BUTTON_RELEASE);
		}
		g_assert_cmpuint (runs, ==, 1);
		e2_option_tree_del_direct (set, &iter);
	}
	e2_toolbar_recreate_all ();
}

/* Actions which show a menu may be started from any button */
static void check_other_button (void)
{
	GtkWidget *window = gtk_window_new (GTK_WINDOW_POPUP), *button = gtk_button_new_with_label ("Test");
	gtk_container_add (GTK_CONTAINER (window), button);
	gtk_widget_show_all (window);
	pump ();
#ifdef USE_GTK3_22
	g_assert_cmpint (e2_toolbar_get_button_gravity (button), ==, GDK_GRAVITY_SOUTH_WEST);
#else
	GtkWidget *menu = gtk_menu_new ();
	GtkAllocation place;
	gint x, y, left, top;
	gboolean push;
	e2_toolbar_set_menu_position (GTK_MENU (menu), &x, &y, &push, button);
	gdk_window_get_origin (gtk_widget_get_window (button), &left, &top);
	gtk_widget_get_allocation (button, &place);
	g_assert_cmpint (x, ==, left + place.x);
	g_assert_cmpint (y, ==, top + place.y + place.height);
	gtk_widget_destroy (menu);
#endif
	gtk_widget_destroy (window);
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"styles of toggle buttons", check_styles},
	{"destroyed buttons", check_destroyed_button},
	{"another button", check_other_button},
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
