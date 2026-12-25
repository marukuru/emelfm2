/* Configuration files may have been written by another version, or edited by the
 * user. */
#define _GNU_SOURCE
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
#include <string.h>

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

static gboolean tick (gpointer data)
{
	const struct { const gchar *name; void (*run) (void); } checks[] = {
		{"lines", check_lines}, {"truncated", check_truncated}, {"truncated-unknown", check_truncated}};
	const gchar *wanted = g_getenv ("E2_CONFIG_PHASE");
	guint i;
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
