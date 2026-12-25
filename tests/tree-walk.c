/* Walking through a tree of directories: the reports about the items, and what
 * happens when the walk is stopped or a directory vanishes. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_fs.h"
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

static gchar *root;	/* directory for the items of one check */

static void run (const gchar *command)
{
	gint status = -1;
	gchar *arguments[] = {"sh", "-ec", (gchar *) command, NULL};
	g_assert_true (g_spawn_sync (root, arguments, NULL, G_SPAWN_SEARCH_PATH,
		NULL, NULL, NULL, NULL, &status, NULL));
	g_assert_cmpint (status, ==, 0);
}

typedef struct
{
	GPtrArray *reports;
	const gchar *stop, *remove;	/* items where the walk is stopped, or which are deleted */
} Walk;

static E2_TwResult report (const gchar *path, const struct stat *statbuf, E2_TwStatus status, gpointer data)
{
	Walk *walk = data;
	const gchar *kind = "?", *name = path + strlen (root);
	switch (status)
	{
		case E2TW_F: kind = "file"; break;
		case E2TW_SL: kind = "link"; break;
		case E2TW_SLN: kind = "broken"; break;
		case E2TW_D: kind = "directory"; break;
		case E2TW_DRR: kind = "repaired"; break;
		case E2TW_DL: kind = "unopened"; break;
		case E2TW_DNR: kind = "unreadable"; break;
		case E2TW_DP: kind = "end"; break;
		case E2TW_NS: kind = "unknown"; break;
		default: break;
	}
	g_ptr_array_add (walk->reports, g_strdup_printf ("%s %s", (*name == '/') ? name + 1 : ".", kind));
	if (walk->remove != NULL && !strcmp (name, walk->remove) && status == E2TW_D)
		run ("rm -r a/b");
	return (walk->stop != NULL && !strcmp (name, walk->stop) && status != E2TW_DP) ?
		E2TW_STOP : E2TW_CONTINUE;
}

static gint compare (gconstpointer a, gconstpointer b)
{
	return strcmp (*(const gchar **) a, *(const gchar **) b);
}

/* The order of the items in a directory is arbitrary, so the reports are sorted */
static gchar *walk_tree (Walk *walk, gint depth, E2_TwFlags flags, gboolean *result)
{
	walk->reports = g_ptr_array_new_with_free_func (g_free);
	*result = e2_fs_tw (root, report, walk, depth, flags E2_ERR_NONE());
	g_ptr_array_sort (walk->reports, compare);
	g_ptr_array_add (walk->reports, NULL);
	gchar *joined = g_strjoinv ("|", (gchar **) walk->reports->pdata);
	g_ptr_array_free (walk->reports, TRUE);
	return joined;
}

static void expect (gint depth, E2_TwFlags flags, const gchar *expected)
{
	Walk walk = { 0 };
	gboolean result;
	gchar *reports = walk_tree (&walk, depth, flags, &result);
	g_assert_cmpstr (reports, ==, expected);
	g_assert_true (result);
	g_free (reports);
}

static void check_items (void)
{
	run ("mkdir a a/b c; touch a/1 a/b/2");
	expect (-1, E2TW_PHYS, ". directory|. end|a directory|a end|a/1 file|a/b directory|a/b end|a/b/2 file|"
		"c directory|c end");
	expect (-1, E2TW_PHYS | E2TW_NODIR, "a/1 file|a/b/2 file");
	expect (1, E2TW_PHYS | E2TW_XQT, ". directory|. end|a unopened|c unopened");
}

static void check_links (void)
{
	run ("mkdir a; touch 1 a/2; ln -s 1 relative; ln -s \"$PWD/1\" absolute; ln -s ../1 a/up; "
		"ln -s 2 a/beside; ln -s relative indirect; ln -s nowhere broken; ln -s ../nowhere a/broken; ln -s a to-a");
	expect (-1, E2TW_PHYS, ". directory|. end|1 file|a directory|a end|a/2 file|a/beside link|a/broken broken|"
		"a/up link|absolute link|broken broken|indirect link|relative link|to-a link");
	expect (-1, E2TW_XQT, ". directory|. end|1 file|a directory|a end|a/2 file|a/beside link|a/broken broken|"
		"a/up link|absolute link|broken broken|indirect link|relative link|"
		"to-a directory|to-a end|to-a/2 file|to-a/beside link|to-a/broken broken|to-a/up link");
}

/* The other items are still processed if a directory is deleted meanwhile */
static void check_vanished (void)
{
	Walk walk = { .remove = "/a/b" };
	gboolean result;
	run ("mkdir -p a/b a/c a/a d; touch a/c/1 a/a/2 d/3");
	gchar *reports = walk_tree (&walk, -1, E2TW_PHYS | E2TW_XQT, &result);
	g_assert_cmpstr (reports, ==, ". directory|. end|a directory|a end|a/a directory|a/a end|a/a/2 file|"
		"a/b directory|a/c directory|a/c end|a/c/1 file|d directory|d end|d/3 file");
	g_assert_true (result);
	g_free (reports);
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"items", check_items},
	{"links", check_links},
	{"vanished directory", check_vanished},
};

static gboolean run_all (gpointer unused)
{
	const gchar *wanted = g_getenv ("E2_TREE_WALK_CHECK");
	guint i;
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
	{
		if (wanted != NULL && strstr (checks[i].name, wanted) == NULL)
			continue;
		gchar *name = g_strdup_printf ("%u", i);
		root = g_build_filename (g_getenv ("E2_TREE_WALK_TEST"), name, NULL);
		g_free (name);
		g_assert_cmpint (g_mkdir (root, 0755), ==, 0);
		alarm (20);	/* some problem would be an endless loop */
		checks[i].run ();
		alarm (0);
		g_free (root);
		g_print ("%s: passed\n", checks[i].name);
	}
	g_print ("tree walk checks passed\n");
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, run_all, NULL);
}
