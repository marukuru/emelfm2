/* Configuration files may have been written by another version, or edited by the
 * user, and data from them can be imported at any time. */
#define _GNU_SOURCE
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cache.h"
#include "e2_cl_option.h"
#include "e2_config_dialog.h"
#include "e2_dialog.h"
#include "e2_keybinding.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
#include <dlfcn.h>
#include <signal.h>
#include <string.h>
#include <sys/resource.h>

#define UPDATED_BOOKMARKS "one|/src/foo-0.3.1\ntwo|/media/192.0.2.1\nthree|/src/plugin_foo-0.5.3\n"

static gint64 deadline;
extern GtkWidget *config_dialog;

/* The program looks for the plugin which updates old files only where it gets installed */
GModule *g_module_open (const gchar *name, GModuleFlags flags)
{
	GModule *(*open) (const gchar *, GModuleFlags) = dlsym (RTLD_NEXT, "g_module_open");
	const gchar *plugins = g_getenv ("E2_PLUGINS_DIR");
	if (name == NULL || plugins == NULL || !g_str_has_prefix (name, PLUGINS_DIR G_DIR_SEPARATOR_S))
		return open (name, flags);
	gchar *path = g_strconcat (plugins, name + strlen (PLUGINS_DIR), NULL);
	GModule *module = open (path, flags);
	g_free (path);
	return module;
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

static GtkTreeModel *get_rows (const gchar *option)
{
	return e2_option_get_simple ((gchar *) option)->ex.tree.model;
}

/* Rows of the topmost level, with the columns separated like in the file */
static gchar *get_text (const gchar *option, const gint *columns, guint count)
{
	GtkTreeModel *model = get_rows (option);
	GString *text = g_string_new (NULL);
	GtkTreeIter iter;
	gint row;
	guint i;
	for (row = 0; gtk_tree_model_iter_nth_child (model, &iter, NULL, row); row++)
		for (i = 0; i < count; i++)
		{
			gchar *value;
			gtk_tree_model_get (model, &iter, columns[i], &value, -1);
			g_string_append_printf (text, "%s%c", value, (i < count - 1) ? '|' : '\n');
			g_free (value);
		}
	return g_string_free (text, FALSE);
}

static void check_bookmarks (const gchar *expected)
{
	const gint columns[] = {0, 3};
	gchar *text = get_text ("bookmarks", columns, G_N_ELEMENTS (columns));
	g_assert_cmpstr (text, ==, expected);
	g_free (text);
}

static void check_aliases (const gchar *expected)
{
	const gint columns[] = {0, 2};
	gchar *text = get_text ("command-aliases", columns, G_N_ELEMENTS (columns));
	g_assert_cmpstr (text, ==, expected);
	g_free (text);
}

static gboolean find_row (GtkTreeModel *model, GtkTreePath *path, GtkTreeIter *iter, gpointer data)
{
	gchar *text, **wanted = data;
	gtk_tree_model_get (model, iter, GPOINTER_TO_INT (wanted[1]), &text, -1);
	if (wanted[0] == NULL || !g_strcmp0 (text, wanted[0]))
		wanted[2] = GUINT_TO_POINTER (GPOINTER_TO_UINT (wanted[2]) + 1);
	g_free (text);
	return FALSE;
}

/* How many rows at any level have the text in the column, all rows if it's NULL */
static guint count_rows (const gchar *option, gint column, const gchar *text)
{
	gpointer wanted[] = {(gpointer) text, GINT_TO_POINTER (column), NULL};
	gtk_tree_model_foreach (get_rows (option), find_row, wanted);
	return GPOINTER_TO_UINT (wanted[2]);
}

/* A file without the comments, so options directly follow the end of a tree */
static void check_lines (void)
{
	check_bookmarks ("one|/first\n");
	g_assert_cmpstr (e2_option_str_get ("command-xterm"), ==, "after-bookmarks");
	check_aliases ("a|true\n");
	g_assert_cmpstr (e2_option_str_get ("command-viewer"), ==, "after-aliases");
	g_assert_cmpstr (e2_option_str_get ("command-editor"), ==, "after-unknown");
	/* the default is kept if the value is unknown */
	g_assert_cmpint (e2_option_sel_get ("commandbar-style"), ==, 1);
	g_assert_cmpint (e2_option_sel_get ("taskbar-style"), ==, 4);
}

/* A file which ends within a tree */
static void check_truncated (void)
{
	/* the rows which are there replace the default ones, those of an unknown tree don't matter */
	if (!strcmp (g_getenv ("E2_CONFIG_PHASE"), "truncated"))
		check_bookmarks ("one|/first\ntwo|/second\n");
	g_assert_cmpstr (e2_option_str_get ("command-xterm"), ==, "before-tree");
}

static void check_date (gboolean advanced, gint format)
{
	g_assert_cmpint (e2_option_bool_get ("advanced-config"), ==, advanced);
	g_assert_cmpint (e2_option_sel_get ("date-string"), ==, format);
}

/* A file of an older version */
static void check_update (void)
{
	const gint icons[] = {1};
	gchar *text;
	check_date (TRUE, 5);
	g_assert_cmpstr (e2_option_str_get ("custom-date-format"), ==, "%Y");
	g_assert_cmpstr (app.cfgfile_version, ==, VERSION RELEASE);
	g_assert_cmpstr (e2_option_str_get ("usage-help-doc"), ==, "/usr/share/doc/emelfm2-" VERSION "/USAGE");
	/* these aren't versions or icons of this program */
	check_bookmarks (UPDATED_BOOKMARKS);
	check_aliases ("server|ssh 10.0.0.5\n");
	text = get_text ("panebar1", icons, G_N_ELEMENTS (icons));
	g_assert_cmpstr (text, ==, "/icons/own_48.png\nbookmark\nplugin-du\n");
	g_free (text);
	g_assert_cmpuint (count_rows ("plugins", FILE_COL, "e2p_foreach.so"), ==, 1);
	g_assert_cmpuint (count_rows ("plugins", SIG_COL, "foreach"), ==, 1);
	g_assert_cmpuint (count_rows ("plugins", SIG_COL, "du"), ==, 1);
	/* new key bindings, except the one which would replace another */
	g_assert_cmpuint (count_rows ("keybindings", 3, "file.owners"), ==, 1);
	g_assert_cmpuint (count_rows ("keybindings", 3, "file.permissions"), ==, 1);
	g_assert_cmpuint (count_rows ("keybindings", 1, "<Control>l"), ==, 1);
	g_assert_cmpuint (count_rows ("keybindings", 3, "file.view"), ==, 1);
}

/* Key bindings without most of the categories, which have to be added then */
static void check_categories (void)
{
	const gchar *categories[] = {_C(17), _C(23), _C(33), _C(12), _C(5), _C(28)};
	guint i;
	for (i = 0; i < G_N_ELEMENTS (categories); i++)
		g_assert_cmpuint (count_rows ("keybindings", 0, categories[i]), ==, 1);
	/* that must not change the other rows */
	g_assert_cmpuint (count_rows ("keybindings", 1, "F2"), ==, 1);
	g_assert_cmpuint (count_rows ("keybindings", 0, "") + G_N_ELEMENTS (categories), ==,
		count_rows ("keybindings", 0, NULL));
}

/* Data of a very old version are replaced by the defaults, after a question */
static void check_defaults (void)
{
	g_assert_cmpstr (e2_option_str_get ("command-xterm"), !=, "imported");
	g_assert_cmpuint (count_rows ("keybindings", 3, "file.rename"), ==, 1);
}

static GtkWidget *find_widget (GtkWidget *widget, GType type, const gchar *text)
{
	GtkWidget *found = NULL;
	if (GTK_IS_LABEL (widget) && !strcmp (gtk_label_get_text (GTK_LABEL (widget)), text))
		found = gtk_widget_get_ancestor (widget, type);
	else if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && found == NULL; child = child->next)
			found = find_widget (child->data, type, text);
		g_list_free (children);
	}
	return found;
}

static void press (GtkWidget *dialog, const gchar *label)
{
	GtkWidget *button = find_widget (dialog, GTK_TYPE_BUTTON, label);
	if (button == NULL)
		g_error ("no button '%s'", label);
	gtk_button_clicked (GTK_BUTTON (button));
}

/* The one with the text in a page of the dialog */
static GtkEntry *find_entry (GtkWidget *widget, const gchar *suffix)
{
	GtkEntry *entry = NULL;
	if (GTK_IS_ENTRY (widget) && g_str_has_suffix (gtk_entry_get_text (GTK_ENTRY (widget)), suffix))
		entry = GTK_ENTRY (widget);
	else if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && entry == NULL; child = child->next)
			entry = find_entry (child->data, suffix);
		g_list_free (children);
	}
	return entry;
}

static GtkWidget *find_dialog (void)
{
	GtkWidget *dialog = NULL;
	GList *windows = gtk_window_list_toplevels (), *window;
	for (window = windows; window != NULL; window = window->next)
		if (GTK_IS_DIALOG (window->data) && gtk_widget_get_mapped (window->data))
			dialog = window->data;
	g_list_free (windows);
	return dialog;
}

static gchar *get_output (void)
{
	GtkTextIter start, end;
	gtk_text_buffer_get_bounds (app.tab.buffer, &start, &end);
	return gtk_text_buffer_get_text (app.tab.buffer, &start, &end, TRUE);
}

typedef struct
{
	const gchar *file, *choice;	/* the choice is a label */
	const gchar *groups[3];
	void (*check) (void);
	const gchar *message;	/* of an error, or NULL */
} Import;

static void check_all (void)
{
	check_bookmarks (UPDATED_BOOKMARKS);
	check_aliases ("server|ssh 10.0.0.5\n");
	g_assert_cmpstr (e2_option_str_get ("command-xterm"), ==, "imported");
	g_assert_cmpuint (count_rows ("plugins", FILE_COL, "e2p_foreach.so"), ==, 1);
	g_assert_nonnull (e2_plugins_get_installed ("foreach" VERSION));
	/* the dialog is part of this one, which isn't wanted any more */
	g_assert_null (e2_plugins_get_installed ("config" VERSION));
	g_assert_nonnull (e2_plugins_get_installed ("du" VERSION));
	check_date (TRUE, 5);
}

static void check_groups (void)
{
	check_date (FALSE, 1);
	check_bookmarks (UPDATED_BOOKMARKS);
	check_aliases ("mine|true\n");
	g_assert_cmpstr (e2_option_str_get ("command-xterm"), ==, "mine");
	g_assert_nonnull (e2_plugins_get_installed ("config" VERSION));
	g_assert_nonnull (e2_plugins_get_installed ("du" VERSION));
}

static void check_nongroups (void)
{
	check_date (TRUE, 5);
	check_bookmarks ("mine|/mine\n");
	check_aliases ("mine|true\n");
	g_assert_cmpstr (e2_option_str_get ("command-xterm"), ==, "imported");
	g_assert_nonnull (e2_plugins_get_installed ("du" VERSION));
}

static void check_nothing (void)
{
	check_date (FALSE, 1);
	check_bookmarks ("mine|/mine\n");
	check_aliases ("mine|true\n");
	g_assert_cmpstr (e2_option_str_get ("command-xterm"), ==, "mine");
	g_assert_nonnull (e2_plugins_get_installed ("du" VERSION));
}

static void check_partly (void)
{
	check_bookmarks ("one|/src/foo-0.3.1\n");
	g_assert_cmpstr (e2_option_str_get ("command-xterm"), ==, "imported");
	/* contents of unknown trees aren't options */
	g_assert_null (g_hash_table_lookup (options_queue, "\tpart"));
}

static void set_rows (gchar *option, const gchar **lines)
{
	E2_OptionSet *set = e2_option_get_simple (option);
	gchar **copy = g_strdupv ((gchar **) lines);
	gtk_tree_store_clear (GTK_TREE_STORE (set->ex.tree.model));
	g_assert_true (e2_option_tree_set_from_array (option, copy, NULL, NULL));
	g_strfreev (copy);
}

static void check_alias (const gchar *command, const gchar *expected)
{
	gchar *copy = g_strdup (command), *result = e2_alias_apply (copy, &app.aliases);
	g_assert_cmpstr (result, ==, expected);
	g_free (result);
	g_free (copy);
}

/* Replacing of commands by aliases */
static void check_alias_use (void)
{
	const gchar *aliases[] = {"command-aliases=<",
		"one|false|two \\2", "two|false|three -x \\2", "three|true|four \\1\\2", "four|true|never",
		"tab|true|a\\tb \\2", "twice|true|\\2 and \\2", "plain|true|simple", "bad(|true|never",
		"|true|never", "end|true|last", ">", NULL};
	set_rows ("command-aliases", aliases);
	e2_alias_sync (&app.aliases);
	/* the result is the target for the next aliases, unless there's a stop */
	check_alias ("one arg", "four three -x arg");
	check_alias ("three arg", "four three arg");
	/* references in the command are kept */
	check_alias ("two sed 's/\\(a\\)/\\1\\2/'", "four three -x sed 's/\\(a\\)/\\1\\2/'");
	/* another escape before the reference */
	check_alias ("tab arg", "a\\tb arg");
	check_alias ("twice x", "x and x");
	check_alias ("plain  x y", "simple x y");
	check_alias ("plainer x", "plainer x");
	check_alias ("end", "last");
	check_alias ("oneself", "oneself");
	check_alias ("", "");
	const gchar *none[] = {"command-aliases=<", ">", NULL};
	set_rows ("command-aliases", none);
	e2_alias_sync (&app.aliases);
	check_alias ("one arg", "one arg");
}

static void set_mine (void)
{
	const gchar *bookmarks[] = {"bookmarks=<", "mine|||/mine", ">", NULL};
	const gchar *aliases[] = {"command-aliases=<", "mine|true|true", ">", NULL};
	gchar *config = g_strdup_printf ("true|true||||e2p_config.so|%s|", g_getenv ("E2_PLUGINS_DIR"));
	gchar *du = g_strdup_printf ("true|true||||e2p_du.so|%s|", g_getenv ("E2_PLUGINS_DIR"));
	const gchar *plugins[] = {"plugins=<", config, du, ">", NULL};
	set_rows ("bookmarks", bookmarks);
	set_rows ("command-aliases", aliases);
	set_rows ("plugins", plugins);
	g_free (config);
	g_free (du);
	e2_plugins_load_configured ();
	e2_option_str_set_direct (e2_option_get_simple ("command-xterm"), "mine");
	e2_option_bool_set ("advanced-config", FALSE);
	e2_option_sel_set ("date-string", 1);
	gtk_text_buffer_set_text (app.tab.buffer, "", 0);
}

typedef struct
{
	const Import *import;
	guint step;
} Steps;

/* While the action waits for the end of its dialog */
static gboolean use_dialog (gpointer data)
{
	Steps *steps = data;
	GtkWidget *dialog;
	gboolean more = TRUE;
	guint i;
	CLOSEBGL
	g_assert_cmpint (g_get_monotonic_time (), <, deadline);
	if ((dialog = find_dialog ()) != NULL)
		switch (steps->step++)
		{
			case 0:
			{
				const gchar *config = g_getenv ("E2_CONFIG_NAME");
				gtk_entry_set_text (find_entry (dialog, config), steps->import->file);
				/* these have an effect only if that's chosen */
				press (dialog, "specific group option(s)");
				for (i = 0; i < 3 && steps->import->groups[i] != NULL; i++)
					press (dialog, steps->import->groups[i]);
				press (dialog, steps->import->choice);
				press (dialog, "Apply");
				break;
			}
			default:
				gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
				more = FALSE;
				break;
		}
	OPENBGL
	return more;
}

static void check_import (void)
{
	const Import imports[] =
	{
		{"old", "all options", {NULL}, check_all, NULL},
		{"old", "specific group option(s)", {"bookmarks"}, check_groups, NULL},
		{"old", "all 'non-group' options", {"bookmarks"}, check_nongroups, NULL},
		{"old", "specific group option(s)", {NULL}, check_nothing, NULL},
		{"old", "specific group option(s)", {"bookmarks"}, check_groups, NULL},
		{"ancient", "all options", {NULL}, check_nothing, "Incompatible format - "},
		{"missing", "all options", {NULL}, check_nothing, "Error reading file "},
		{"partial", "all options", {NULL}, check_partly, "Bad configuration data for unknown, not installed"},
	};
	guint i;
	for (i = 0; i < G_N_ELEMENTS (imports); i++)
	{
		set_mine ();
		gchar *path = g_build_filename (g_getenv ("E2_CONFIG_TEST"), imports[i].file, NULL);
		Import import = imports[i];
		import.file = path;
		Steps steps = {&import, 0};
		g_timeout_add (20, use_dialog, &steps);
		OPENBGL
		e2_action_run_simple_from ("configure.manage", NULL, app.main_window);
		CLOSEBGL
		gchar *output = get_output ();
		if (steps.step < 2)
			g_error ("the dialog wasn't used: '%s'", output);
		pump ();
		imports[i].check ();
		if (imports[i].message == NULL)
			g_assert_cmpstr (output, ==, "");
		else if (strstr (output, imports[i].message) == NULL)
			g_error ("no '%s' in '%s'", imports[i].message, output);
		g_free (output);
		g_free (path);
		g_print ("import %u: passed\n", i + 1);
	}
}

static void run_action (guint group, guint member)
{
	gchar *name = g_strconcat (_A(group), ".", _A(member), NULL);
	OPENBGL
	e2_action_run_simple_from (name, NULL, app.main_window);
	CLOSEBGL
	g_free (name);
}

static void check_file (void)
{
	OPENBGL
	e2_option_check_config_files (NULL);
	CLOSEBGL
	pump ();
}

static void open_dialog (guint which)
{
	if (which == 0)
		run_action (3, 34);	/* configure.application */
	else
		e2_filetype_dialog_edit_create (NULL);
}

/* Options mustn't be replaced while a dialog uses them */
static void check_dialogs (void)
{
	gchar *path = g_build_filename (e2_cl_options.config_dir, default_config_file, NULL);
	guint i;
	check_file ();
	for (i = 0; i < 2; i++)
	{
		gchar *text = g_strdup_printf ("# emelFM2 (v " VERSION RELEASE ")\ncommand-xterm=changed%u\n", i);
		open_dialog (i);
		pump ();
		GtkWidget *dialog = find_dialog ();
		g_assert_nonnull (dialog);
		g_assert_true (g_file_set_contents (path, text, -1, NULL));
		app.config_mtime = 0;
		e2_option_str_set_direct (e2_option_get ("command-xterm"), "mine");
		check_file ();
		run_action (3, 43);	/* configure.default */
		open_dialog (1 - i);
		pump ();
		g_assert_true (find_dialog () == dialog);
		g_assert_cmpstr (e2_option_str_get ("command-xterm"), ==, "mine");
		gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_DELETE_EVENT);
		pump ();
		g_assert_null (find_dialog ());
		check_file ();
		gchar *expected = g_strdup_printf ("changed%u", i);
		g_assert_cmpstr (e2_option_str_get ("command-xterm"), ==, expected);
		g_free (expected);
		g_free (text);
	}
	g_free (path);
}

/* The file is read again, if wanted, when it has been changed elsewhere */
static void check_reload (void)
{
	guint i;
	check_date (TRUE, 5);
	for (i = 0; i < 2; i++)
	{
		e2_option_refresh (TRUE, TRUE);
		pump ();
		check_date (TRUE, 5);
		g_assert_cmpstr (e2_option_str_get ("custom-date-format"), ==, "%Y");
	}
	/* a custom format isn't available in basic mode */
	e2_option_bool_set ("advanced-config", FALSE);
	e2_option_refresh (TRUE, TRUE);
	check_date (FALSE, 4);
	e2_option_sel_set ("date-string", 5);
	check_date (FALSE, 4);
}

static gboolean reset_again (gpointer count)
{
	run_action (3, 43);	/* configure.default */
	return (++*(guint *)count < 3);
}

/* The user may be too quick */
static void check_nested (void)
{
	guint count = 0;
	g_idle_add_full (G_PRIORITY_HIGH, reset_again, &count, NULL);
	run_action (3, 43);
	while (count < 3)
		pump ();
	g_assert_cmpint (e2_option_int_get ("command-line-history-max"), >, 0);
	run_action (3, 43);
	pump ();
}

/* Get the check item for an option in any menu */
static GtkWidget *find_option_item (const gchar *option)
{
	GtkWidget *found = NULL;
	GList *windows = gtk_window_list_toplevels (), *window, *item;
	for (window = windows; window != NULL; window = window->next)
	{
		GtkWidget *menu = gtk_bin_get_child (GTK_BIN (window->data));
		if (!GTK_IS_MENU (menu))
			continue;
		GList *items = gtk_container_get_children (GTK_CONTAINER (menu));
		for (item = items; item != NULL; item = item->next)
			if (GTK_IS_CHECK_MENU_ITEM (item->data) && g_signal_handler_find (item->data,
				G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, e2_option_get (option)) != 0)
					found = item->data;
		g_list_free (items);
	}
	g_list_free (windows);
	return found;
}

/* Menus with options still exist for some time after they have been closed */
static void check_menus (void)
{
	const gchar *options[] = {
#ifndef E2_VTE
		"show-output-window-on-output",
#endif
		"command-line-show-output-on-focus-in", "command-line-hide-output-on-focus-out",
		"output-jump-new", "output-jump-new-following", "output-jump-new-end"};
	guint i;
	run_action (10, 31);	/* another output tab, except with a terminal */
	run_action (10, 88);	/* its context menu */
	pump ();
	for (i = 0; i < G_N_ELEMENTS (options); i++)
	{
		GtkWidget *item = find_option_item (options[i]);
		g_assert_nonnull (item);
		gboolean value = e2_option_bool_get ((gchar *)options[i]);
		g_assert_cmpint (gtk_check_menu_item_get_active (GTK_CHECK_MENU_ITEM (item)), ==, value);
		gtk_check_menu_item_set_active (GTK_CHECK_MENU_ITEM (item), !value);
		g_assert_cmpint (e2_option_bool_get ((gchar *)options[i]), ==, !value);
	}
	run_action (10, 45);	/* remove the tab */
	pump ();
	e2_option_sel_set ("output-wrap-mode", 0);
	g_assert_cmpint (gtk_text_view_get_wrap_mode (app.tab.text), ==, GTK_WRAP_NONE);
	e2_option_sel_set ("output-wrap-mode", 2);
	g_assert_cmpint (gtk_text_view_get_wrap_mode (app.tab.text), !=, GTK_WRAP_NONE);
	e2_option_bool_set ("output-jump-new", !e2_option_bool_get ("output-jump-new"));
}

static volatile gint looking;

/* Threads for tasks and for refreshing need options at any time */
static gpointer look_up (gpointer data)
{
	guint count = 0;
	while (g_atomic_int_get (&looking))
	{
		const gchar *text = e2_option_str_get ("command-xterm");
		g_assert_true (!strcmp (text, "xterm") || !strcmp (text, "own"));
		g_assert_cmpint (e2_option_int_get ("command-line-history-max"), >, 0);
		g_assert_nonnull (e2_option_get ("confirm-delete"));
		count++;
	}
	return GUINT_TO_POINTER (count);
}

/* All options are registered again when the configuration is reset or changed */
static void check_renewal (void)
{
	E2_OptionSet *xterm = e2_option_get ("command-xterm");
	gint mode;
	guint i;
	run_action (10, 31);	/* another output tab, except with a terminal */
	const gchar *text = e2_option_str_get ("command-xterm");
	gchar *copy = g_strdup (text);
	g_atomic_int_set (&looking, TRUE);
	GThread *thread = g_thread_new ("options", look_up, NULL);
	for (i = 0; i < 4; i++)
	{
		e2_option_str_set_direct (xterm, "own");
		run_action (3, 43);	/* configure.default */
		pump ();
		/* pointers to options are remembered here and there */
		g_assert_true (e2_option_get ("command-xterm") == xterm);
		g_assert_cmpstr (e2_option_str_get_direct (xterm), ==, "xterm");
		g_assert_true (e2_option_get ("output-jump-new") == app.output.opt_jump);
	}
	g_atomic_int_set (&looking, FALSE);
	g_assert_cmpuint (GPOINTER_TO_UINT (g_thread_join (thread)), >, 0);
	/* somebody may still use a string when the option gets another one */
	g_assert_cmpstr (text, ==, copy);
	g_free (copy);
	/* the output tabs still follow the option for wrapping lines */
	for (mode = 2; mode >= 0; mode--)
	{
		e2_option_sel_set ("output-wrap-mode", mode);
		g_assert_cmpint (gtk_text_view_get_wrap_mode (app.tab.text) == GTK_WRAP_NONE, ==, mode == 0);
	}
}

static guint counted;

static gboolean count_key (gpointer from, E2_ActionRuntime *art)
{
	g_assert_cmpstr (art->data, ==, "count");
	counted++;
	return TRUE;
}

static gboolean reset_keys (gpointer from, E2_ActionRuntime *art)
{
	run_action (3, 43);	/* configure.default */
	g_assert_cmpstr (art->data, ==, "reset");
	return TRUE;
}

static gboolean press_key (GtkWidget *widget, guint keyval)
{
	gboolean used = FALSE;
	GdkEventKey *event = (GdkEventKey *) gdk_event_new (GDK_KEY_PRESS);
	event->window = g_object_ref (gtk_widget_get_window (app.main_window));
	event->keyval = keyval;
	event->string = g_strdup ("");
#ifdef USE_GTK3_0
	gdk_event_set_device ((GdkEvent *) event, gdk_seat_get_keyboard (
		gdk_display_get_default_seat (gdk_display_get_default ())));
#endif
	g_signal_emit_by_name (widget, "key-press-event", event, &used);
	gdk_event_free ((GdkEvent *) event);
	return used;
}

/* An action may change the key bindings, when it's run by one of them */
static void check_keys (void)
{
	E2_Action count = {g_strdup ("test.count"), count_key};
	E2_Action reset = {g_strdup ("test.reset"), reset_keys};
	e2_action_register (&count);
	e2_action_register (&reset);
	guint i;
	for (i = 0; i < 20; i++)
		pump ();	/* until the bindings are read */
	/* several bindings of the same key, and a chain of keys */
	g_assert_true (press_key (app.main_window, GDK_F11));
	g_assert_cmpuint (counted, ==, 2);
	g_assert_true (press_key (app.main_window, GDK_F12));
	g_assert_cmpuint (counted, ==, 3);
	g_assert_true (press_key (app.main_window, GDK_F11));
	g_assert_cmpuint (counted, ==, 4);
	g_assert_true (press_key (app.main_window, GDK_F11));
	g_assert_cmpuint (counted, ==, 6);
	/* the bindings are replaced while the next key is awaited */
	g_assert_true (press_key (app.main_window, GDK_F12));
	g_assert_cmpuint (counted, ==, 7);
	e2_keybinding_clean ();
	press_key (app.main_window, GDK_F11);
	g_assert_cmpuint (counted, ==, 7);
	e2_keybinding_register_all ();
	for (i = 0; i < 20; i++)
		pump ();
	/* they are replaced by an action */
	g_assert_true (press_key (app.main_window, GDK_F10));
	g_assert_cmpuint (counted, ==, 7);
	e2_keybinding_output_help ("");
}

static void nothing (void)
{
}

/* Edit a cell of a row, returns the entry in it */
static GtkWidget *start_edit (GtkWidget *view, const gchar *row, gint column)
{
	GtkTreePath *path = gtk_tree_path_new_from_string (row);
	gtk_tree_view_expand_all (GTK_TREE_VIEW (view));
	gtk_tree_view_set_cursor (GTK_TREE_VIEW (view), path,
		gtk_tree_view_get_column (GTK_TREE_VIEW (view), column), TRUE);
	gtk_tree_path_free (path);
	pump ();
	GList *children = gtk_container_get_children (GTK_CONTAINER (view)), *child;
	GtkWidget *entry = NULL;
	for (child = children; child != NULL; child = child->next)
		if (GTK_IS_ENTRY (child->data))
			entry = child->data;
	g_list_free (children);
	return entry;
}

static void check_cell (const gchar *option, const gchar *row, gint column, const gchar *expected)
{
	GtkTreeIter iter;
	gchar *value;
	g_assert_true (gtk_tree_model_get_iter_from_string (get_rows (option), &iter, row));
	gtk_tree_model_get (get_rows (option), &iter, column, &value, -1);
	g_assert_cmpstr (value, ==, expected);
	g_free (value);
}

static GtkWidget *open_page (gchar *option)
{
	e2_config_dialog_single (option, nothing, TRUE);
	pump ();
	g_assert_nonnull (config_dialog);
	/* there's no window manager which does this */
	gdk_window_focus (gtk_widget_get_window (config_dialog), GDK_CURRENT_TIME);
	guint i, steady = 0;
	for (i = 0; i < 300 && steady < 20; i++)
	{
		pump ();
		steady = gtk_window_has_toplevel_focus (GTK_WINDOW (config_dialog)) ? steady + 1 : 0;
	}
	g_assert_cmpuint (steady, ==, 20);
	return e2_option_get (option)->widget;
}

static gint count_bindings (void)
{
	GtkTreeIter iter;
	g_assert_true (gtk_tree_model_get_iter_first (get_rows ("keybindings"), &iter));
	return gtk_tree_model_iter_n_children (get_rows ("keybindings"), &iter);
}

/* Keys work as usual after a cell has been edited */
static void check_edits (void)
{
	guint i;
	/* Escape ends an edit, and then closes the dialog */
	for (i = 0; i < 3; i++)
	{
		GtkWidget *view = open_page ("command-aliases");
		GtkWidget *entry = start_edit (view, "0", 0);
		g_assert_nonnull (entry);
		gtk_entry_set_text (GTK_ENTRY (entry), "new");
		if (i == 0)
			press_key (config_dialog, GDK_Escape);
		else if (i == 1)
			gtk_widget_activate (entry);
		else
			gtk_widget_grab_focus (view);
		pump ();
		check_cell ("command-aliases", "0", 0, (i == 1) ? "new" : "a");
		g_assert_nonnull (config_dialog);
		press_key (config_dialog, GDK_Escape);
		pump ();
		g_assert_null (config_dialog);
		g_print ("edit %u: passed\n", i);
	}
	/* key bindings, with keys which cancel, which can't be used and which can, or without any */
	const guint keys[] = {GDK_Escape, GDK_Num_Lock, GDK_F5, 0};
	for (i = 0; i < G_N_ELEMENTS (keys); i++)
	{
		GtkWidget *view = open_page ("keybindings");
		GtkWidget *entry = start_edit (view, "0:0", 1);
		g_assert_nonnull (entry);
		if (keys[i] == 0)
			gtk_widget_grab_focus (view);
		else
			press_key (config_dialog, keys[i]);
		pump ();
		check_cell ("keybindings", "0:0", 1, (keys[i] == GDK_F5) ? "F5" : "F10");
		g_assert_nonnull (config_dialog);
		/* the mnemonic of a button, without changing the binding */
		GtkWidget *button = find_widget (config_dialog, GTK_TYPE_BUTTON, "Add");
		g_assert_nonnull (button);
		GtkTreePath *path = gtk_tree_path_new_from_string ("0:1");
		gtk_tree_view_set_cursor (GTK_TREE_VIEW (view), path, NULL, FALSE);
		gtk_tree_path_free (path);
		gtk_widget_mnemonic_activate (button, FALSE);
		gint count = count_bindings ();
		guint wait;
		for (wait = 0; wait < 100 && count_bindings () == count; wait++)
			pump ();	/* the button is shown as pressed for some time */
		g_assert_cmpint (count_bindings (), ==, count + 1);
		check_cell ("keybindings", "0:0", 1, (keys[i] == GDK_F5) ? "F5" : "F10");
		press_key (config_dialog, GDK_Escape);
		pump ();
		g_assert_null (config_dialog);
		check_cell ("keybindings", "0:0", 1, "F10");
		g_print ("key edit %u: passed\n", i);
	}
	/* the keys of a mnemonic may be wanted for a binding */
	GtkWidget *view = open_page ("keybindings");
	g_assert_nonnull (start_edit (view, "0:0", 1));
	gtk_widget_mnemonic_activate (find_widget (config_dialog, GTK_TYPE_BUTTON, "Add"), FALSE);
	pump ();
	check_cell ("keybindings", "0:0", 1, "<Alt>a");
	/* nor is there a problem when the dialog is closed during an edit */
	g_assert_nonnull (start_edit (view, "0:0", 1));
	gtk_dialog_response (GTK_DIALOG (config_dialog), GTK_RESPONSE_DELETE_EVENT);
	pump ();
	g_assert_null (config_dialog);
	press_key (app.main_window, GDK_F10);
}

/* Answer the question about rows which are to be deleted */
static gboolean confirm (gpointer data)
{
	GtkWidget *dialog = find_dialog ();
	if (dialog == NULL || dialog == config_dialog)
		return TRUE;
	CLOSEBGL
	press (dialog, "Delete");
	OPENBGL
	return FALSE;
}

/* The buttons of pages with rows */
static void check_rows (void)
{
	guint i;
	GtkWidget *view = open_page ("panebar1");
	press (config_dialog, "Replicate");
	/* only numbers of panes are changed */
	check_cell ("panebar1", "0", 3, "pane.go_back");
	check_cell ("panebar1", "0", 4, "1");
	check_cell ("panebar1", "1", 4, "/disk2/2025");
	check_cell ("panebar1", "2", 3, "pane1.set_filters");
	gboolean shown = FALSE;
	g_signal_emit_by_name (view, "popup-menu", &shown);
	pump ();
	press (config_dialog, "Down");
	press (config_dialog, "Up");
	check_cell ("panebar1", "0", 4, "1");
	press_key (config_dialog, GDK_Escape);
	pump ();
	check_cell ("panebar1", "0", 4, "/own");

	/* all rows of a plugin are deleted, also if one of them is the last row or if nothing else is left */
	const gchar *plugins[][2] = {{"e2p_other.so", "0@other"}, {"e2p_test.so", "0@test"},
		{"e2p_test.so", "1@test"}, {"e2p_test.so", "2@test"}};
	GtkTreeStore *store = GTK_TREE_STORE (get_rows ("plugins"));
	gtk_tree_store_clear (store);
	for (i = 0; i < G_N_ELEMENTS (plugins); i++)
	{
		GtkTreeIter iter;
		gtk_tree_store_insert_with_values (store, &iter, NULL, -1,
			FILE_COL, plugins[i][0], SIG_COL, plugins[i][1], -1);
	}
	for (i = 0; i < 2; i++)
	{
		view = open_page ("plugins");
		if (i == 1)
		{
			GtkTreeIter iter;
			g_assert_true (gtk_tree_model_get_iter_first (get_rows ("plugins"), &iter));
			gtk_tree_store_remove (GTK_TREE_STORE (get_rows ("plugins")), &iter);
		}
		GtkTreePath *path = gtk_tree_path_new_from_string (i == 0 ? "1" : "0");
		gtk_tree_view_set_cursor (GTK_TREE_VIEW (view), path, NULL, FALSE);
		gtk_tree_path_free (path);
		g_timeout_add (50, confirm, NULL);
		press (config_dialog, "Remove");
		pump ();
		g_assert_cmpint (gtk_tree_model_iter_n_children (get_rows ("plugins"), NULL), ==, 1 - i);
		press_key (config_dialog, GDK_Escape);
		pump ();
		g_assert_cmpint (gtk_tree_model_iter_n_children (get_rows ("plugins"), NULL), ==, 4);
	}
}

/* Text of any kind is the same after the options were read again, except for line breaks
 * and what would be confused with a separator or with the level of a row */
static void check_texts (void)
{
	const gchar *texts[][2] = {
		{"plain", NULL}, {"a|b\\|c||", NULL}, {">more", NULL}, {"#1", NULL}, {"\\n", NULL},
		{"two\nlines\r\n", "two lines  "}, {"back\\", "back\\ "}, {"\\", "\\ "}, {"\ttab\t", " tab\t"}};
	GtkTreeModel *model = get_rows ("command-aliases");
	guint i;
	gtk_tree_store_clear (GTK_TREE_STORE (model));
	for (i = 0; i < G_N_ELEMENTS (texts); i++)
	{
		GtkTreeIter iter;
		gtk_tree_store_insert_with_values (GTK_TREE_STORE (model), &iter, NULL, -1,
			0, texts[i][0], 1, TRUE, 2, texts[i][0], -1);
	}
	e2_option_str_set_direct (e2_option_get ("command-xterm"), "two\nbookmarks=<\nlines");
	e2_option_file_write (NULL);
	e2_option_refresh (TRUE, TRUE);
	pump ();
	model = get_rows ("command-aliases");
	g_assert_cmpint (gtk_tree_model_iter_n_children (model, NULL), ==, G_N_ELEMENTS (texts));
	for (i = 0; i < G_N_ELEMENTS (texts); i++)
	{
		gchar *row = g_strdup_printf ("%u", i);
		const gchar *expected = (texts[i][1] != NULL) ? texts[i][1] : texts[i][0];
		check_cell ("command-aliases", row, 0, expected);
		/* there's nothing after the last column */
		gchar *end = g_strdelimit (g_strdup (texts[i][0]), "\n\r", ' ');
		check_cell ("command-aliases", row, 2, g_strchomp (end));
		g_free (end);
		g_free (row);
	}
	g_assert_cmpstr (e2_option_str_get ("command-xterm"), ==, "two bookmarks=< lines");
}

static void write_config (void)
{
	e2_option_file_write (NULL);
}

static guint count_files (const gchar *directory)
{
	guint count = 0;
	GDir *dir = g_dir_open (directory, 0, NULL);
	g_assert_nonnull (dir);
	while (g_dir_read_name (dir) != NULL)
		count++;
	g_dir_close (dir);
	return count;
}

/* When the data can't be written completely, the former files are kept */
static void check_full (void)
{
	const struct
	{
		const gchar *file;
		void (*write) (void);
	} files[] = {{default_config_file, write_config}, {"cache", e2_cache_file_write}};
	const gchar *directory = e2_cl_options.config_dir;
	struct rlimit limit, small;
	guint i;
	signal (SIGXFSZ, SIG_IGN);
	g_assert_cmpint (getrlimit (RLIMIT_FSIZE, &limit), ==, 0);
	small = limit;
	for (i = 0; i < G_N_ELEMENTS (files); i++)
	{
		gchar *path = g_build_filename (directory, files[i].file, NULL);
		gchar *before, *after, *output, *expected;
		files[i].write ();
		g_assert_true (g_file_get_contents (path, &before, NULL, NULL));
		guint count = count_files (directory);
		/* a part of the last buffer, which is written only at the end */
		small.rlim_cur = strlen (before) - 20;
		g_assert_cmpint (setrlimit (RLIMIT_FSIZE, &small), ==, 0);
		files[i].write ();
		/* the first buffer already */
		small.rlim_cur = 100;
		g_assert_cmpint (setrlimit (RLIMIT_FSIZE, &small), ==, 0);
		files[i].write ();
		g_assert_cmpint (setrlimit (RLIMIT_FSIZE, &limit), ==, 0);
		g_assert_true (g_file_get_contents (path, &after, NULL, NULL));
		g_assert_cmpstr (before, ==, after);
		g_assert_cmpuint (count_files (directory), ==, count);
		output = get_output ();
		expected = g_strdup_printf ("%s - %s", path, g_strerror (EFBIG));
		g_assert_nonnull (strstr (output, expected));
		g_assert_null (strstr (before, "(null)"));
		g_free (path);
		g_free (before);
		g_free (after);
		g_free (output);
		g_free (expected);
	}
}

static gboolean tick (gpointer data)
{
	const struct { const gchar *name; void (*run) (void); } checks[] = {
		{"lines", check_lines}, {"truncated", check_truncated}, {"truncated-unknown", check_truncated},
		{"defaults", check_defaults},
		{"categories", check_categories},
		{"update", check_update},
		{"import", check_import},
		{"reload", check_reload},
		{"dialogs", check_dialogs},
		{"nested", check_nested},
		{"menus", check_menus},
		{"renewal", check_renewal},
		{"full", check_full},
		{"edits", check_edits}, {"aliases", check_alias_use},
		{"rows", check_rows},
		{"texts", check_texts},
		{"keys", check_keys}};
	const gchar *wanted = g_getenv ("E2_CONFIG_PHASE");
	guint i;
	if (app.main_window == NULL && !strcmp (wanted, "defaults"))
	{
		CLOSEBGL
		GtkWidget *dialog = find_dialog ();
		if (dialog != NULL)
			press (dialog, "Apply");
		OPENBGL
	}
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| g_atomic_int_get (&curr_view->listcontrols.cd_working)
		|| g_atomic_int_get (&curr_view->listcontrols.refresh_working))
		return TRUE;
	CLOSEBGL
	deadline = g_get_monotonic_time () + 40 * G_TIME_SPAN_SECOND;
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
		if (!strcmp (checks[i].name, wanted))
		{
			checks[i].run ();
			g_print ("config checks passed: %s\n", wanted);
		}
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
