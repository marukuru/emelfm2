/* Dialogs which are about an item show its name as it is. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_dialog.h"
#include "e2_filestore.h"
#include "e2_icons.h"
#include "e2_menu.h"
#include "e2_option.h"
#include "e2_plugins.h"
#include "e2_task.h"
#include <string.h>
#include <unistd.h>

/* Neither a format nor markup */
#define NAME "100%s & <b>%n.txt"

extern pthread_mutex_t task_mutex;

/* What the next dialog is expected to show */
static const gchar *expected;
static guint finished;

/* Expects BGL closed, like all functions here */
static void pump (void)
{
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

/* The dialogs may have a main loop of their own, or belong to another thread */
static gboolean finish_dialog (gpointer unused)
{
	GtkWidget *dialog = current_dialog ();
	if (dialog == NULL)
		return TRUE;
	CLOSEBGL
	if (!shows (dialog, expected))
		g_error ("no '%s' in the dialog '%s'", expected, gtk_window_get_title (GTK_WINDOW (dialog)));
	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_NO);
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
		gtk_button_clicked (GTK_BUTTON (find_button (dialog, "Hidden")));
		clicks++;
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
	gint64 deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
	while (finished < count || current_dialog () != NULL || task_active ())
	{
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		pump ();
	}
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

static void check_items (void)
{
	guint i;
	expected = NAME;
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
	for (i = 0; i < G_N_ELEMENTS (commands); i++)
	{
		guint count = finished + 1;
		expected = commands[i].prompt;
		g_timeout_add (50, finish_dialog, NULL);
		g_assert_true (e2_utils_expand_macros ((gchar *) commands[i].command, NULL) == GINT_TO_POINTER (1));
		await_dialog (count);
	}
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

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"names in dialogs", check_items},
	{"buttons in dialogs", check_buttons},
	{"prompts in commands", check_prompts},
	{"labels from the user", check_labels},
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
	guint i;
	for (i = 0; i < G_N_ELEMENTS (dialogs); i++)
		if (dialogs[i].plugin != NULL)
			load_plugin (dialogs[i].plugin);
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
	{
		if (wanted != NULL && strstr (checks[i].name, wanted) == NULL)
			continue;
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
