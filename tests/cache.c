/* Data survive being written to the cache file and read again, whatever their content. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cache.h"
#include "e2_cl_option.h"
#include <string.h>
#include <unistd.h>

extern gint stored_col_order[2][MAX_COLUMNS];

static const gchar *items[] =
{
	"#include <stdio.h>", "<b>", ">/dev/null", "\\>file", "\\=x", "\\", "make CFLAGS=<",
	"  indented and\ttrailing  ", "two\nlines\n>\n", "injected=<", ">", "\304\326 \316\261\316\262\nx"
};

static GList *list, *unterminated, *not_a_list;
static gchar *string;
static gint number, not_a_number;
static gint64 size;

static void check_items (GList *found)
{
	guint i;
	for (i = 0; i < G_N_ELEMENTS (items); i++, found = found->next)
	{
		g_assert_nonnull (found);
		g_assert_cmpstr (found->data, ==, items[i]);
	}
	g_assert_null (found);
}

static void write_items (void)
{
	guint i;
	e2_cache_list_register ("test-list", &list);
	g_assert_null (list);
	for (i = 0; i < G_N_ELEMENTS (items); i++)
		list = g_list_append (list, g_strdup (items[i]));
	e2_cache_str_register ("test-string", &string, "default");
	g_assert_cmpstr (string, ==, "default");
	string = "first line\ninjected=second line";
	e2_cache_int_register ("test-number", &number, 5);
	g_assert_cmpint (number, ==, 5);
	number = -6;
	e2_cache_int64_register ("test-size", &size, 0);
	size = G_GINT64_CONSTANT (6442450944);
	/* the name of a directory in the history looks like the content of the file */
	g_assert_nonnull (strstr (app.pane1.view.dir, "\n>\ninjected=<\n"));
	app.pane1.view.size_filter.size = size;
}

static void read_items (void)
{
	e2_cache_list_register ("test-list", &list);
	check_items (list);
	/* parking and claiming that again makes no difference */
	e2_cache_unregister ("test-list");
	g_assert_null (list);
	e2_cache_list_register ("test-list", &list);
	check_items (list);
	e2_cache_str_register ("test-string", &string, "default");
	g_assert_cmpstr (string, ==, "first line");
	e2_cache_unregister ("test-string");
	e2_cache_str_register ("test-string", &string, "default");
	g_assert_cmpstr (string, ==, "first line");
	e2_cache_int_register ("test-number", &number, 5);
	g_assert_cmpint (number, ==, -6);
	e2_cache_int64_register ("test-size", &size, 0);
	g_assert_cmpint (size, ==, G_GINT64_CONSTANT (6442450944));
	g_assert_cmpint (app.pane1.view.size_filter.size, ==, size);
	g_assert_false (e2_cache_check ("injected"));
}

static void read_damaged (void)
{
	gint pane, i;
	/* invalid data were replaced by defaults, without which there would be
	 * attempts to use non-existent columns etc */
	for (pane = 0; pane < 2; pane++)
	{
		ViewInfo *view = (pane == 0) ? &app.pane1.view : &app.pane2.view;
		g_assert_cmpint (view->sort_column, ==, FILENAME);
		g_assert_cmpint (view->sort_order, ==, GTK_SORT_ASCENDING);
		g_assert_cmpint (view->size_filter.op, ==, GT);
		g_assert_cmpint (view->date_filter.op, ==, GT);
		g_assert_cmpint (view->date_filter.time_type, ==, MTIME);
		for (i = 0; i < MAX_COLUMNS; i++)
			g_assert_cmpint (stored_col_order[pane][i], ==, i);
	}
	/* data of the wrong type */
	e2_cache_list_register ("test-number", &not_a_list);
	g_assert_null (not_a_list);
	e2_cache_int_register ("test-list", &not_a_number, 7);
	g_assert_cmpint (not_a_number, ==, 7);
	/* the end of the file is missing */
	e2_cache_list_register ("test-unterminated", &unterminated);
	g_assert_nonnull (unterminated);
	g_assert_cmpstr (unterminated->data, ==, "one");
	g_assert_cmpstr (unterminated->next->data, ==, "two");
	g_assert_null (unterminated->next->next);
}

static gboolean busy (ViewInfo *view)
{
	return g_atomic_int_get (&view->listcontrols.cd_working)
		|| g_atomic_int_get (&view->listcontrols.refresh_working);
}

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (&app.pane1.view) || busy (&app.pane2.view) || *app.pane1.view.dir == '\0')
		return TRUE;
	const gchar *phase = g_getenv ("E2_CACHE_PHASE");
	if (strcmp (phase, "write") == 0)
		write_items ();
	else if (strcmp (phase, "read") == 0)
		read_items ();
	else
		read_damaged ();
	g_print ("cache checks passed: %s\n", phase);
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (300, tick, NULL);
}
