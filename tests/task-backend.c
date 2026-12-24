/* Copying, moving, linking and renaming of items by the functions which do the
 * work of the tasks, especially when existing items are replaced. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_fs.h"
#include "e2_option.h"
#include "e2_task.h"
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

static gchar *root;	/* directory for the items of one check */

static gchar *path (const gchar *name)
{
	return g_build_filename (root, name, NULL);
}

/* What the item has, "->target" for a link, "*" for a directory, or NULL if
 * there's no such item */
static gchar *content (const gchar *name)
{
	gchar *item = path (name), *text = NULL;
	struct stat sb;
	if (g_lstat (item, &sb) == 0)
	{
		if (S_ISLNK (sb.st_mode))
		{
			gchar *target = g_file_read_link (item, NULL);
			text = g_strconcat ("->", target, NULL);
			g_free (target);
		}
		else if (S_ISDIR (sb.st_mode))
			text = g_strdup ("*");
		else
			g_assert_true (g_file_get_contents (item, &text, NULL, NULL));
	}
	g_free (item);
	return text;
}

static void expect (const gchar *name, const gchar *expected)
{
	gchar *text = content (name);
	if (g_strcmp0 (text, expected) != 0)
		g_error ("%s is '%s' instead of '%s'", name, text, expected);
	g_free (text);
}

/* Create a directory, link or file, according to the content as above */
static void create (const gchar *name, const gchar *text)
{
	gchar *item = path (name), *parent = g_path_get_dirname (item);
	g_assert_cmpint (g_mkdir_with_parents (parent, 0755), ==, 0);
	if (!strcmp (text, "*"))
		g_assert_cmpint (g_mkdir (item, 0755), ==, 0);
	else if (g_str_has_prefix (text, "->"))
		g_assert_cmpint (symlink (text + 2, item), ==, 0);
	else
	{	/* not g_file_set_contents (), that needs a longer name for some time */
		FILE *file = g_fopen (item, "w");
		g_assert_nonnull (file);
		g_assert_cmpint (fputs (text, file), >=, 0);
		g_assert_cmpint (fclose (file), ==, 0);
	}
	g_free (parent);
	g_free (item);
}

static void expect_count (const gchar *name, guint expected)
{
	gchar *item = path (name);
	GDir *dir = g_dir_open (item, 0, NULL);
	const gchar *entry;
	GString *found = g_string_new (NULL);
	guint count = 0;
	while ((entry = g_dir_read_name (dir)) != NULL)
	{
		g_string_append_printf (found, " %.40s", entry);
		count++;
	}
	g_dir_close (dir);
	if (count != expected)
		g_error ("%s has %u items instead of %u:%s", name, count, expected, found->str);
	g_string_free (found, TRUE);
	g_free (item);
}

typedef enum { COPY, MOVE, LINK, RENAME } Operation;

static gboolean perform (Operation operation, const gchar *from, const gchar *to)
{
	gchar *source = path (from), *destination = path (to);
	gboolean done = FALSE;
	switch (operation)
	{
		case COPY:
			done = e2_task_backend_copy (source, destination, E2_FTM_NORMAL);
			break;
		case MOVE:
			done = e2_task_backend_move (source, destination);
			break;
		case LINK:
			done = e2_task_backend_link (source, destination);
			break;
		case RENAME:
			done = e2_task_backend_rename (source, destination);
			break;
	}
	g_free (source);
	g_free (destination);
	return done;
}

/* A temporary name is needed while an item is replaced. Its suffix must not
 * make it too long. */
static void check_long_names (void)
{
	gchar *name = g_strnfill (255, 'n');
	create ("source", "new");
	create (name, "old");
	g_assert_true (perform (COPY, "source", name));
	expect (name, "new");
	expect_count (".", 2);
	g_free (name);
}

/* A new name which isn't possible is an error, not a reason to hang */
static void check_too_long_names (void)
{
	gchar *name = g_strnfill (300, 'n');
	create ("source", "new");
	g_assert_false (perform (RENAME, "source", name));
	expect ("source", "new");
	expect_count (".", 1);
	g_free (name);
}

/* A copied link has the same target as the original one */
static void check_link_targets (void)
{
	const gchar *targets[] = {"->../lib/file", "->./tmp", "->file", "->sub/../file",
		"->../../usr/nothing", "->..", "->/nowhere/at all"};
	guint i;
	e2_option_bool_set ("relative-symlinks", FALSE);
	create ("one/lib/file", "text");
	for (i = 0; i < G_N_ELEMENTS (targets); i++)
	{
		gchar *name = g_strdup_printf ("one/bin/link%u", i);
		create (name, targets[i]);
		g_free (name);
	}
	g_assert_true (perform (COPY, "one", "two"));
	for (i = 0; i < G_N_ELEMENTS (targets); i++)
	{
		gchar *name = g_strdup_printf ("two/bin/link%u", i);
		expect (name, targets[i]);
		g_free (name);
	}
	e2_option_bool_set ("relative-symlinks", TRUE);
}

static void expect_link (const gchar *name, const gchar *target)
{
	gchar *item = path (name);
	expect (name, target);
	if (!g_file_test (item, G_FILE_TEST_EXISTS))
		g_error ("%s%s leads to nowhere", name, target);
	g_free (item);
}

/* Relative links lead to where the original ones do, or to the copy of that */
static void check_relative_links (void)
{
	g_assert_true (e2_option_bool_get ("relative-symlinks"));
	create ("one/lib/file", "text");
	create ("one/lib/link", "->file");
	create ("one/bin/link", "->../lib/file");
	create ("one/bin/outer", "->../../outer");
	create ("outer", "text");
	create ("other/deep", "*");
	g_assert_true (perform (COPY, "one", "other/deep/two"));
	expect_link ("other/deep/two/lib/link", "->file");
	expect_link ("other/deep/two/bin/link", "->../lib/file");
	expect_link ("other/deep/two/bin/outer", "->../../../../outer");
	/* without their directory */
	g_assert_true (perform (COPY, "one/lib/link", "other/deep/link1"));
	expect_link ("other/deep/link1", "->../../one/lib/file");
	g_assert_true (perform (COPY, "one/bin/link", "other/deep/link2"));
	expect_link ("other/deep/link2", "->../../one/lib/file");
	/* new ones */
	g_assert_true (perform (LINK, "one/lib/file", "one/bin/new"));
	expect_link ("one/bin/new", "->../lib/file");
	/* in a directory which is reached through a link */
	create ("alias", "->other/deep");
	g_assert_true (perform (LINK, "one/lib/file", "alias/new"));
	expect_link ("other/deep/new", "->../../one/lib/file");
	g_assert_true (perform (COPY, "one/bin/link", "alias/link3"));
	expect_link ("other/deep/link3", "->../../one/lib/file");
	g_assert_true (perform (COPY, "alias/link3", "one/bin/link3"));
	expect_link ("one/bin/link3", "->../lib/file");
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"replacing an item with a long name", check_long_names},
	{"too long name", check_too_long_names},
	{"targets of copied links", check_link_targets},
	{"relative links", check_relative_links},
};

static gboolean run (gpointer unused)
{
	const gchar *wanted = g_getenv ("E2_TASK_BACKEND_CHECK");
	guint i;
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
	{
		if (wanted != NULL && strstr (checks[i].name, wanted) == NULL)
			continue;
		gchar *name = g_strdup_printf ("%u", i);
		root = g_build_filename (g_getenv ("E2_TASK_BACKEND_TEST"), name, NULL);
		g_free (name);
		g_assert_cmpint (g_mkdir (root, 0755), ==, 0);
		alarm (20);	/* some problem would be an endless loop */
		checks[i].run ();
		alarm (0);
		g_free (root);
		g_print ("%s: passed\n", checks[i].name);
	}
	g_print ("task backend checks passed\n");
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, run, NULL);
}
