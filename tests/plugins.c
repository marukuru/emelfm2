/* Plugins can be loaded, hidden and unloaded at any time, as they are set in the
 * configuration, and whatever uses them. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_filestore.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
#include "e2_task.h"
#include "e2_toolbar.h"
#include <glib/gstdio.h>
#include <string.h>

extern GtkWidget *config_dialog;
extern pthread_mutex_t task_mutex;

typedef struct
{
	const gchar *file, *signature;
	gboolean load, menu;
} Row;

static gint64 deadline;

static void set_deadline (void)
{
	deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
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

static GtkTreeModel *get_rows (void)
{
	return e2_option_get_simple ("plugins")->ex.tree.model;
}

/* What's done by the dialog for the configuration of plugins */
static void configure (const Row *rows, guint count)
{
	GtkTreeStore *store = GTK_TREE_STORE (get_rows ());
	guint i;
	gtk_tree_store_clear (store);
	for (i = 0; i < count; i++)
		gtk_tree_store_insert_with_values (store, NULL, NULL, -1,
			LOAD_COL, rows[i].load, MENU_COL, rows[i].menu, LABEL_COL, "", ICON_COL, "", TIP_COL, "",
			FILE_COL, rows[i].file, PATH_COL, g_getenv ("E2_PLUGINS_DIR"), SIG_COL, rows[i].signature, -1);
	e2_plugins_update_configured ();
}

static void check_rows (const Row *rows, guint count)
{
	GtkTreeModel *model = get_rows ();
	GtkTreeIter iter;
	GString *expected = g_string_new (NULL), *found = g_string_new (NULL);
	const gchar *format = "\n%s %s loaded:%d menu:%d";
	guint i;
	for (i = 0; i < count; i++)
		g_string_append_printf (expected, format, rows[i].file, rows[i].signature, rows[i].load, rows[i].menu);
	for (i = 0; gtk_tree_model_iter_nth_child (model, &iter, NULL, i); i++)
	{
		gchar *file, *signature;
		gboolean load, menu;
		gtk_tree_model_get (model, &iter, LOAD_COL, &load, MENU_COL, &menu,
			FILE_COL, &file, SIG_COL, &signature, -1);
		g_string_append_printf (found, format, file, signature, load, menu);
		g_free (file);
		g_free (signature);
	}
	g_assert_cmpstr (found->str, ==, expected->str);
	g_string_free (expected, TRUE);
	g_string_free (found, TRUE);
}

#define CONFIGURE(rows) configure (rows, G_N_ELEMENTS (rows))
#define CHECK_ROWS(rows) check_rows (rows, G_N_ELEMENTS (rows))

/* Signatures of actions in the menu */
static void check_menu (const gchar *expected)
{
	GString *found = g_string_new (NULL);
	guint i;
	for (i = 0; i < app.plugacts->len; i++)
	{
		PluginAction *action = g_ptr_array_index (app.plugacts, i);
		g_string_append_printf (found, "%s%s", (i > 0) ? " " : "", action->signature);
		g_assert_true (e2_action_get (action->aname) == action->action);
	}
	g_assert_cmpstr (found->str, ==, expected);
	g_string_free (found, TRUE);
}

static void check_loaded (const gchar *plugin, const gchar *action, gboolean loaded)
{
	gchar *key = g_strconcat (plugin, VERSION, NULL);
	g_assert_cmpint (e2_plugins_get_installed (key) != NULL, ==, loaded);
	g_assert_cmpint (e2_action_get (action) != NULL, ==, loaded);
	g_free (key);
}

static GtkWidget *find_button (GtkWidget *widget, const gchar *text)
{
	GtkWidget *button = NULL;
	if (GTK_IS_LABEL (widget) && !strcmp (gtk_label_get_text (GTK_LABEL (widget)), text))
		button = gtk_widget_get_ancestor (widget, GTK_TYPE_BUTTON);
	else if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && button == NULL; child = child->next)
			button = find_button (child->data, text);
		g_list_free (children);
	}
	return button;
}

/* From any state before that, at the start and later */
static void check_config (const Row *before, guint count_before, const Row *after, guint count_after,
	const gchar *menu)
{
	const Row all[] = {
		{"e2p_selmatch.so", "2@selmatch", TRUE, TRUE},
		{"e2p_timeset.so", "timeset", TRUE, TRUE},
		{"e2p_selmatch.so", "1@selmatch", TRUE, TRUE},
		{"e2p_du.so", "du", TRUE, TRUE}};
	guint i;
	for (i = 0; i < 4; i++)
	{
		if (i == 1)
			e2_plugins_unload_all (FALSE);
		else if (i == 2)
			CONFIGURE (all);
		configure (before, count_before);
		check_rows (after, count_after);
		check_menu (menu);
	}
}

#define CHECK_CONFIG(before, after, menu) \
	check_config (before, G_N_ELEMENTS (before), after, G_N_ELEMENTS (after), menu)

static void check_unload (void)
{
	const Row before[] = {
		{"e2p_du.so", "du", TRUE, TRUE},
		{"e2p_timeset.so", "timeset", TRUE, FALSE},
		{"e2p_selmatch.so", "1@selmatch", TRUE, TRUE},
		{"e2p_selmatch.so", "2@selmatch", TRUE, FALSE}};
	const Row after[] = {
		{"e2p_du.so", "du", FALSE, TRUE},
		{"e2p_timeset.so", "timeset", FALSE, FALSE},
		{"e2p_selmatch.so", "1@selmatch", FALSE, TRUE},
		{"e2p_selmatch.so", "2@selmatch", FALSE, FALSE}};
	CHECK_CONFIG (before, before, "du 1@selmatch");
	check_loaded ("du", "file.du", TRUE);
	check_loaded ("timeset", "file.timeset", TRUE);
	check_loaded ("selmatch", "filelist.selmatchpart", TRUE);
	CHECK_CONFIG (after, after, "");
	check_loaded ("du", "file.du", FALSE);
	check_loaded ("timeset", "file.timeset", FALSE);
	check_loaded ("selmatch", "filelist.selmatchpart", FALSE);
}

static void check_removal (void)
{
	const Row rows[] = {{"e2p_glob.so", "glob", TRUE, TRUE}};
	CHECK_CONFIG (rows, rows, "glob");
	check_loaded ("glob", "filelist.glob", TRUE);
	check_loaded ("du", "file.du", FALSE);
	check_loaded ("timeset", "file.timeset", FALSE);
	check_loaded ("selmatch", "filelist.selmatchpart", FALSE);
}

static void check_hiding (void)
{
	const Row rows[] = {{"e2p_du.so", "du", TRUE, FALSE}};
	CHECK_CONFIG (rows, rows, "");
	check_loaded ("du", "file.du", TRUE);
}

/* All actions of a plugin are loaded if any of them is */
static void check_parts (void)
{
	const Row before[] = {
		{"e2p_selmatch.so", "2@selmatch", FALSE, TRUE},
		{"e2p_selmatch.so", "1@selmatch", TRUE, TRUE},
		{"e2p_tag.so", "1@tag", TRUE, TRUE},
		{"e2p_tag.so", "2@tag", FALSE, TRUE}};
	const Row after[] = {
		{"e2p_selmatch.so", "2@selmatch", TRUE, FALSE},
		{"e2p_selmatch.so", "1@selmatch", TRUE, TRUE},
		{"e2p_tag.so", "1@tag", TRUE, TRUE},
		{"e2p_tag.so", "2@tag", TRUE, FALSE}};
	const Row missing[] = {
		{"e2p_selmatch.so", "2@selmatch", TRUE, TRUE},
		{"e2p_du.so", "du", FALSE, TRUE}};
	const Row added[] = {
		{"e2p_selmatch.so", "2@selmatch", TRUE, TRUE},
		{"e2p_du.so", "du", FALSE, TRUE},
		{"e2p_selmatch.so", "1@selmatch", TRUE, FALSE}};
	CHECK_CONFIG (before, after, "1@selmatch 1@tag");
	check_loaded ("selmatch", "filelist.selmatch", TRUE);
	check_loaded ("tag", "filelist.retag", TRUE);
	CHECK_CONFIG (missing, added, "2@selmatch");
	check_loaded ("selmatch", "filelist.selmatch", TRUE);
	check_loaded ("tag", "filelist.retag", FALSE);
}

/* The first row is used */
static void check_repetition (void)
{
	const Row before[] = {
		{"e2p_du.so", "du", TRUE, TRUE},
		{"e2p_timeset.so", "timeset", FALSE, TRUE},
		{"e2p_du.so", "du", TRUE, FALSE},
		{"e2p_timeset.so", "timeset", FALSE, FALSE},
		{"e2p_missing.so", "missing", TRUE, TRUE}};
	const Row after[] = {
		{"e2p_du.so", "du", TRUE, TRUE},
		{"e2p_timeset.so", "timeset", FALSE, TRUE}};
	CHECK_CONFIG (before, after, "du");
}

static void await_message (const gchar *message)
{
	GtkTextIter start, end;
	gchar *text = g_strdup ("");
	while (strstr (text, message) == NULL)
	{
		if (g_get_monotonic_time () > deadline)
			g_error ("no '%s' in the output: %s", message, text);
		pump ();
		g_free (text);
		gtk_text_buffer_get_bounds (app.tab.buffer, &start, &end);
		text = gtk_text_buffer_get_text (app.tab.buffer, &start, &end, TRUE);
	}
	g_free (text);
	gtk_text_buffer_set_text (app.tab.buffer, "", 0);
}

static void run_action (const gchar *action, gchar *argument)
{
	OPENBGL
	e2_action_run_simple_from (action, argument, app.main_window);
	CLOSEBGL
}

/* The button for an action, in any toolbar */
static GtkWidget *find_tool (GtkWidget *widget, const gchar *action)
{
	GtkWidget *found = NULL;
	E2_ToolbarRuntime *bar = g_object_get_data (G_OBJECT (widget), "bar-runtime");
	GtkTreePath *path = g_object_get_data (G_OBJECT (widget), "bar-model-path");
	if (bar != NULL && path != NULL)
	{
		GtkTreeIter iter;
		gchar *name;
		g_assert_true (gtk_tree_model_get_iter (bar->set->ex.tree.model, &iter, path));
		gtk_tree_model_get (bar->set->ex.tree.model, &iter, 3, &name, -1);
		if (!g_strcmp0 (name, action))
			found = widget;
		g_free (name);
	}
	if (found == NULL && GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && found == NULL; child = child->next)
			found = find_tool (child->data, action);
		g_list_free (children);
	}
	return found;
}

/* With the file chooser of the configuration dialog */
static void select_plugin (const gchar *file)
{
	gchar *path = g_build_filename (g_getenv ("E2_PLUGINS_DIR"), file, NULL);
	GtkWidget *chooser = NULL;
	gtk_button_clicked (GTK_BUTTON (find_button (config_dialog, "Select")));
	GList *windows = gtk_window_list_toplevels (), *window;
	for (window = windows; window != NULL; window = window->next)
		if (GTK_IS_FILE_CHOOSER (window->data))
			chooser = window->data;
	g_list_free (windows);
	g_assert_nonnull (chooser);
	/* it may ignore anything while it loads the list of files */
	g_object_add_weak_pointer (G_OBJECT (chooser), (gpointer *) &chooser);
	while (chooser != NULL)
	{
		GSList *files = gtk_file_chooser_get_filenames (GTK_FILE_CHOOSER (chooser));
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		if (g_slist_length (files) == 1 && !strcmp (files->data, path))
			gtk_dialog_response (GTK_DIALOG (chooser), GTK_RESPONSE_OK);
		else
		{
			gtk_file_chooser_unselect_all (GTK_FILE_CHOOSER (chooser));
			gtk_file_chooser_select_filename (GTK_FILE_CHOOSER (chooser), path);
		}
		g_slist_free_full (files, g_free);
		pump ();
	}
	g_free (path);
}

static void check_selection (void)
{
	const Row before[] = {{"e2p_du.so", "du", TRUE, TRUE}};
	/* each one after the selected row */
	const Row after[] = {
		{"e2p_du.so", "du", TRUE, TRUE},
		{"e2p_selmatch.so", "1@selmatch", TRUE, FALSE},
		{"e2p_selmatch.so", "2@selmatch", TRUE, FALSE},
		{"e2p_timeset.so", "timeset", TRUE, FALSE}};
	const gchar *files[] = {"e2p_du.so", "e2p_timeset.so", "e2p_selmatch.so", "e2p_upgrade.so"};
	guint i, j;
	CONFIGURE (before);
	run_action ("configure.plugins", NULL);
	for (i = 0; i < 2; i++)
		for (j = 0; j < G_N_ELEMENTS (files); j++)
		{
			select_plugin (files[j]);
			/* this isn't a change of the plugins yet */
			check_loaded ("du", "file.du", TRUE);
			check_loaded ("timeset", "file.timeset", FALSE);
			check_menu ("du");
		}
	CHECK_ROWS (after);
	/* the row of a loaded plugin can be replaced */
	gtk_tree_store_clear (GTK_TREE_STORE (get_rows ()));
	select_plugin ("e2p_du.so");
	check_loaded ("du", "file.du", TRUE);
	gtk_dialog_response (GTK_DIALOG (config_dialog), E2_RESPONSE_APPLY);
	const Row replaced[] = {{"e2p_du.so", "du", TRUE, FALSE}};
	CHECK_ROWS (replaced);
	check_loaded ("du", "file.du", TRUE);
	check_menu ("");
}

/* The directory of a plugin is recorded only if it's not the default one */
static void check_paths (void)
{
	const struct
	{
		const gchar *path, *directory;
	} plugins[] =
	{
		{PLUGINS_DIR "/e2p_du.so", ""},
		{PLUGINS_DIR "/optional/e2p_du.so", PLUGINS_DIR "/optional"},
		{PLUGINS_DIR "/my/own/e2p_du.so", PLUGINS_DIR "/my/own"},
		{PLUGINS_DIR "-2/e2p_du.so", PLUGINS_DIR "-2"},
		{"/home/e2p_du.so", "/home"},
		{"/e2p_du.so", "/"},
	};
	const Row rows[] = {{"e2p_du.so", "du", TRUE, TRUE}};
	guint i;
	CONFIGURE (rows);
	for (i = 0; i < G_N_ELEMENTS (plugins); i++)
	{
		gchar *path = g_strdup (plugins[i].path), *file, *directory;
		GtkTreeIter iter;
		gtk_tree_store_clear (GTK_TREE_STORE (get_rows ()));
		e2_plugins_store_config_data (get_rows (), NULL, e2_plugins_get_installed ("du" VERSION), TRUE, path);
		g_assert_cmpstr (path, ==, plugins[i].path);
		g_assert_true (gtk_tree_model_get_iter_first (get_rows (), &iter));
		gtk_tree_model_get (get_rows (), &iter, FILE_COL, &file, PATH_COL, &directory, -1);
		g_assert_cmpstr (file, ==, "e2p_du.so");
		g_assert_cmpstr (directory, ==, plugins[i].directory);
		g_free (path);
		g_free (file);
		g_free (directory);
	}
}

/* Toolbar buttons and tasks in the history refer to actions */
static void check_actions (void)
{
	const Row rows[] = {
		{"e2p_du.so", "du", TRUE, TRUE},
		{"e2p_foreach.so", "foreach", TRUE, TRUE}};
	guint i;
	CONFIGURE (rows);
	e2_toolbar_recreate_all ();
	GtkWidget *button = find_tool (app.main_window, "file.du");
	g_assert_nonnull (button);
	for (i = 0; i < 2; i++)
	{
		gtk_tree_selection_select_all (curr_view->selection);
		gtk_widget_mnemonic_activate (button, FALSE);
		await_message ("total size: ");
		gtk_tree_selection_select_all (curr_view->selection);
		run_action ("file.foreach", "true %f");
		await_message ("returned '0'");
		/* as before reading the configuration again */
		e2_plugins_unload_all (FALSE);
		run_action ("history.list", NULL);
		await_message ("file.foreach");
		gtk_widget_mnemonic_activate (button, FALSE);
		await_message ("Cannot run 'file.du'");
		e2_plugins_load_configured ();
	}
}

static gboolean is_task_active (void)
{
	GList *member;
	gboolean active = FALSE;
	pthread_mutex_lock (&task_mutex);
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

static GtkWidget *find_window (const gchar *title)
{
	GList *windows = gtk_window_list_toplevels (), *window;
	GtkWidget *found = NULL;
	for (window = windows; window != NULL; window = window->next)
	{
		const gchar *text = gtk_window_get_title (window->data);
		if (text != NULL && g_str_has_suffix (text, title) && gtk_widget_get_visible (window->data))
			found = window->data;
	}
	g_list_free (windows);
	return found;
}

static GtkWidget *open_dialog (const gchar *action, const gchar *title)
{
	GtkWidget *dialog;
	run_action (action, NULL);
	while ((dialog = find_window (title)) == NULL)
	{
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		pump ();
	}
	return dialog;
}

static void close_dialog (GtkWidget *dialog, const gchar *title)
{
	gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
	while (find_window (title) != NULL || is_task_active ())
	{
		g_assert_cmpint (g_get_monotonic_time (), <, deadline);
		pump ();
	}
}

/* Waits until it's shown */
static void select_item (const gchar *name)
{
	GtkTreeIter iter;
	gboolean found = FALSE;
	while (!found)
	{
		GtkTreeModel *model = curr_view->model;
		guint i;
		for (i = 0; !found && gtk_tree_model_iter_nth_child (model, &iter, NULL, i); i++)
		{
			FileInfo *info;
			gtk_tree_model_get (model, &iter, FINFO, &info, -1);
			found = strcmp (info->filename, name) == 0;
			if (found)
			{
				gtk_tree_selection_unselect_all (curr_view->selection);
				gtk_tree_selection_select_iter (curr_view->selection, &iter);
			}
		}
		if (!found)
		{
			g_assert_cmpint (g_get_monotonic_time (), <, deadline);
			pump ();
		}
	}
}

static gboolean exists (const gchar *name, guint number)
{
	gchar *path = g_strdup_printf ("%s%s.%u", curr_view->dir, name, number);
	gboolean found = g_file_test (path, G_FILE_TEST_EXISTS);
	g_free (path);
	return found;
}

/* Commands for items are kept together with these, though they start later */
static void check_commands (void)
{
	const Row rows[] = {{"e2p_foreach.so", "foreach", TRUE, TRUE}};
	const gchar *names[] = {"file.txt", "other.txt"};
	guint i;
	CONFIGURE (rows);
	gchar *path = g_build_filename (curr_view->dir, names[1], NULL);
	g_assert_true (g_file_set_contents (path, "", 0, NULL));
	g_free (path);
	select_item (names[1]);
	for (i = 0; i < 2; i++)
	{
		gchar *command = g_strdup_printf ("touch %%p.%u", i);
		select_item (names[i]);
		run_action ("file.foreach", command);
		g_free (command);
	}
	for (i = 0; i < 2; i++)
	{
		while (!exists (names[i], i) && !exists (names[i], 1 - i))
		{
			g_assert_cmpint (g_get_monotonic_time (), <, deadline);
			pump ();
		}
		g_assert_false (exists (names[i], 1 - i));
	}
	run_action ("history.list", NULL);
	await_message ("file.foreach touch %p.1");
}

/* A plugin can be unloaded, and loaded again, while its functions are running */
static void check_use (void)
{
	const Row rows[] = {
		{"e2p_foreach.so", "foreach", TRUE, TRUE},
		{"e2p_find.so", "find", TRUE, TRUE},
		{"e2p_rename.so", "rename", TRUE, TRUE}};
	gchar *started = g_build_filename (g_getenv ("E2_PLUGINS_TEST"), "started", NULL);
	gchar *command = g_strdup_printf ("sh -c 'touch %s; sleep 0.3' %%f", started);
	const struct { const gchar *action, *title; } dialogs[] = {
		{"command.detfind", "find"}, {"command.renext", "rename items"}};
	guint i, j;
	CONFIGURE (rows);
	for (i = 0; i < 4; i++)
	{
		gtk_tree_selection_select_all (curr_view->selection);
		run_action ("file.foreach", command);
		while (!g_file_test (started, G_FILE_TEST_EXISTS))
			pump ();
		e2_plugins_unload_all (FALSE);
		if (i % 2)
			e2_plugins_load_configured ();
		await_message ("returned '0'");
		while (is_task_active ())
			pump ();
		g_unlink (started);
		e2_plugins_load_configured ();

		for (j = 0; j < G_N_ELEMENTS (dialogs); j++)
		{
			GtkWidget *dialog = open_dialog (dialogs[j].action, dialogs[j].title);
			e2_plugins_unload_all (FALSE);
			if (i % 2)
				e2_plugins_load_configured ();
			pump ();
			close_dialog (dialog, dialogs[j].title);
			e2_plugins_load_configured ();
		}
	}
	g_free (command);
	g_free (started);
}

/* Their setup can be repeated, and they don't affect each other */
static void check_each (void)
{
	const gchar *file;
	guint i, j, count = 0;
	GDir *dir = g_dir_open (g_getenv ("E2_PLUGINS_DIR"), 0, NULL);
	g_assert_nonnull (dir);
	while ((file = g_dir_read_name (dir)) != NULL)
	{
		if (!g_str_has_prefix (file, "e2p_") || !g_str_has_suffix (file, ".so"))
			continue;
		const Row rows[] = {{file, "", TRUE, TRUE}};
		gchar *name = g_strndup (file + 4, strlen (file) - 7);
		gchar *key = g_strconcat (name, VERSION, NULL);
		for (i = 0; i < 3; i++)
		{
			CONFIGURE (rows);
			Plugin *plugin = e2_plugins_get_installed (key);
			if (!strcmp (name, "upgrade"))	/* it's not for users */
			{
				g_assert_null (plugin);
				g_assert_cmpint (gtk_tree_model_iter_n_children (get_rows (), NULL), ==, 0);
				continue;
			}
			g_assert_nonnull (plugin);
			g_assert_cmpstr (plugin->signature, ==, key);
			g_assert_cmpint (plugin->actscount, >, 0);
			g_assert_cmpint (gtk_tree_model_iter_n_children (get_rows (), NULL), ==, plugin->actscount);
			gchar *actions[plugin->actscount + 1];
			for (j = 0; j < plugin->actscount; j++)
			{
				PluginAction *action = plugin->actsarray + j;
				g_assert_nonnull (action->action);
				g_assert_true (e2_action_get (action->aname) == action->action);
				g_assert_cmpstr (action->label, !=, "");
				actions[j] = g_strdup (action->aname);
			}
			actions[j] = NULL;
			e2_plugins_unload_all (FALSE);
			g_assert_null (e2_plugins_get_installed (key));
			for (j = 0; actions[j] != NULL; j++)
			{
				g_assert_null (e2_action_get (actions[j]));
				g_free (actions[j]);
			}
		}
		g_free (key);
		g_free (name);
		count++;
	}
	g_dir_close (dir);
	g_assert_cmpuint (count, >, 10);
}

static gboolean run_nothing (gpointer from, E2_ActionRuntime *art)
{
	return TRUE;
}

/* In some languages, names of different actions may be the same */
static void check_names (void)
{
	const Row rows[] = {
		{"e2p_selmatch.so", "1@selmatch", TRUE, TRUE},
		{"e2p_selmatch.so", "2@selmatch", TRUE, TRUE},
		{"e2p_du.so", "du", TRUE, TRUE}};
	const gchar *names[] = {"filelist.selmatchpart", "file.du"};
	E2_Action *actions[G_N_ELEMENTS (names)];
	guint i, j;
	e2_plugins_unload_all (FALSE);
	for (i = 0; i < G_N_ELEMENTS (names); i++)
	{
		E2_Action action = {g_strdup (names[i]), run_nothing, FALSE, E2_ACTION_TYPE_ITEM, 0, NULL, NULL};
		actions[i] = e2_action_register (&action);
	}
	for (i = 0; i < 3; i++)
	{
		CONFIGURE (rows);
		check_menu ("1@selmatch");
		check_loaded ("selmatch", "filelist.selmatch", TRUE);
		g_assert_null (e2_plugins_get_installed ("du" VERSION));
		if (i > 0)
			e2_plugins_unload_all (FALSE);
		for (j = 0; j < G_N_ELEMENTS (names); j++)
		{
			g_assert_true (e2_action_get (names[j]) == actions[j]);
			g_assert_cmpstr (actions[j]->name, ==, names[j]);
			g_assert_true (actions[j]->func == run_nothing);
		}
	}
	for (i = 0; i < G_N_ELEMENTS (names); i++)
		g_assert_true (e2_action_unregister (names[i]));
	CONFIGURE (rows);
	check_menu ("1@selmatch 2@selmatch du");
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"plugins in use", check_use},
	{"each plugin", check_each},
	{"names of actions", check_names},
	{"using actions of plugins", check_actions},
	{"unloading plugins", check_unload},
	{"removing plugins", check_removal},
	{"hiding plugins", check_hiding},
	{"partly loaded plugins", check_parts},
	{"repeated and missing plugins", check_repetition},
	{"selecting plugins", check_selection},
	{"paths of plugins", check_paths},
	{"commands for items", check_commands},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| g_atomic_int_get (&curr_view->listcontrols.cd_working)
		|| g_atomic_int_get (&curr_view->listcontrols.refresh_working))
		return TRUE;
	/* part of a name, to run only the matching checks */
	const gchar *wanted = g_getenv ("E2_PLUGINS_CHECK");
	guint i;
	CLOSEBGL
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
	{
		if (wanted != NULL && strstr (checks[i].name, wanted) == NULL)
			continue;
		set_deadline ();
		checks[i].run ();
		pump ();
		g_print ("%s: passed\n", checks[i].name);
	}
	g_print ("plugin checks passed\n");
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
