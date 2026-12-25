/* Configuration files may have been written by another version, or edited by the
 * user. */
#define _GNU_SOURCE
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
#include <dlfcn.h>
#include <string.h>

#define UPDATED_BOOKMARKS "one|/src/foo-0.3.1\ntwo|/media/192.0.2.1\nthree|/src/plugin_foo-0.5.3\n"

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
}

/* A file which ends within a tree */
static void check_truncated (void)
{
	g_assert_cmpstr (e2_option_str_get ("command-xterm"), ==, "before-tree");
}

/* A file of an older version */
static void check_update (void)
{
	const gint icons[] = {1};
	gchar *text;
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

static gboolean tick (gpointer data)
{
	const struct { const gchar *name; void (*run) (void); } checks[] = {
		{"lines", check_lines}, {"truncated", check_truncated}, {"truncated-unknown", check_truncated},
		{"defaults", check_defaults},
		{"categories", check_categories},
		{"update", check_update}};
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
