/* Copying, moving, linking and renaming of items by the functions which do the
 * work of the tasks, especially when existing items are replaced. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_fs.h"
#include "e2_option.h"
#include "e2_task.h"
#include <glib/gstdio.h>
#include <dlfcn.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>

static gchar *root;	/* directory for the items of one check */

/* Names of items which can't be deleted, can't be renamed, or whose name can't
 * be used for any other item */
static const gchar *undeletable, *unrenamable, *irreplaceable;

/* Name of an item which can only be copied, and of a file whose data can't be stored,
 * which is detected when that's closed */
static const gchar *foreign, *unstorable;

static gboolean refuse (const char *name, const gchar *refused)
{
	const char *base = strrchr (name, G_DIR_SEPARATOR);
	if (refused == NULL || strcmp ((base == NULL) ? name : base + 1, refused) != 0)
		return FALSE;
	errno = EPERM;
	return TRUE;
}

int unlink (const char *name)
{
	static int (*next) (const char *);
	if (next == NULL)
		next = dlsym (RTLD_NEXT, "unlink");
	return refuse (name, undeletable) ? -1 : next (name);
}

int remove (const char *name)
{
	static int (*next) (const char *);
	if (next == NULL)
		next = dlsym (RTLD_NEXT, "remove");
	return refuse (name, undeletable) ? -1 : next (name);
}

int rename (const char *from, const char *to)
{
	static int (*next) (const char *, const char *);
	static char aside[PATH_MAX];	/* where the irreplaceable item is now */
	if (next == NULL)
		next = dlsym (RTLD_NEXT, "rename");
	if (refuse (from, foreign))
	{
		errno = EXDEV;
		return -1;
	}
	if (refuse (from, unrenamable) || (strcmp (from, aside) && refuse (to, irreplaceable)))
		return -1;
	int result = next (from, to);
	if (result == 0 && irreplaceable != NULL && refuse (from, irreplaceable))
		g_strlcpy (aside, to, sizeof (aside));
	return result;
}

int close (int fd)
{
	static int (*next) (int);
	if (next == NULL)
		next = dlsym (RTLD_NEXT, "close");
	gboolean fail = FALSE;
	if (unstorable != NULL)
	{
		char link[64], target[PATH_MAX];
		g_snprintf (link, sizeof (link), "/proc/self/fd/%d", fd);
		ssize_t length = readlink (link, target, sizeof (target) - 1);
		if (length > 0)
		{
			target[length] = '\0';
			fail = refuse (target, unstorable);
		}
	}
	int result = next (fd);
	if (fail)
	{
		errno = EDQUOT;
		result = -1;
	}
	return result;
}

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

static mode_t mode_of (const gchar *name)
{
	struct stat sb;
	gchar *item = path (name);
	g_assert_cmpint (g_lstat (item, &sb), ==, 0);
	g_free (item);
	return sb.st_mode & ALLPERMS;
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

/* Existing items of all kinds are replaced, nothing else remains */
static void check_replacing (void)
{
	const Operation operations[] = {COPY, MOVE, LINK, RENAME};
	const gchar *items[] = {"text", "->nowhere", "*"};
	guint i, j, k;
	for (i = 0; i < G_N_ELEMENTS (operations); i++)
	for (j = 0; j < G_N_ELEMENTS (items); j++)
	for (k = 0; k < G_N_ELEMENTS (items); k++)
	{
		gchar *dir = g_strdup_printf ("%u%u%u", i, j, k);
		gchar *from = g_build_filename (dir, "from", NULL);
		gchar *to = g_build_filename (dir, "to", NULL);
		create (from, items[j]);
		create (to, items[k]);
		if (*items[k] == '*')
		{
			gchar *inner = g_build_filename (to, "inner", NULL);
			create (inner, "text");
			g_free (inner);
		}
		g_assert_true (perform (operations[i], from, to));
		if (operations[i] == LINK)
			expect (to, "->from");
		else
		{
			expect (to, items[j]);
			if (*items[j] == '*')
				expect_count (to, 0);
		}
		if (operations[i] == COPY || operations[i] == LINK)
			expect (from, items[j]);
		expect_count (dir, (operations[i] == COPY || operations[i] == LINK) ? 2 : 1);
		g_free (dir);
		g_free (from);
		g_free (to);
	}
}

/* The system does nothing at all if a file is renamed to another of its names */
static void check_same_file (void)
{
	const Operation operations[] = {MOVE, RENAME};
	guint i;
	for (i = 0; i < G_N_ELEMENTS (operations); i++)
	{
		gchar *dir = g_strdup_printf ("%u", i);
		gchar *from = g_build_filename (dir, "from", NULL);
		gchar *to = g_build_filename (dir, "to", NULL);
		create (from, "text");
		gchar *one = path (from), *two = path (to);
		g_assert_cmpint (link (one, two), ==, 0);
		g_assert_true (perform (operations[i], from, to));
		expect (from, NULL);
		expect (to, "text");
		expect_count (dir, 1);
		g_free (one);
		g_free (two);
		g_free (dir);
		g_free (from);
		g_free (to);
	}
}

/* If an existing item can't be replaced, everything is as before */
static void check_impossible_replacing (void)
{
	const Operation operations[] = {COPY, MOVE, LINK, RENAME};
	const gchar *items[] = {"new", "*"};
	guint i, j, k;
	for (i = 0; i < G_N_ELEMENTS (operations); i++)
	for (j = 0; j < G_N_ELEMENTS (items); j++)
	for (k = 0; k < 2; k++)
	{
		gchar *dir = g_strdup_printf ("%u%u%u", i, j, k);
		gchar *from = g_build_filename (dir, "from", NULL);
		gchar *to = g_build_filename (dir, "to", NULL);
		create (from, items[j]);
		create (to, "old");
		irreplaceable = "to";
		unrenamable = (k == 0) ? NULL : "to";
		if (perform (operations[i], from, to))
			g_error ("operation %u claims to have succeeded", operations[i]);
		unrenamable = irreplaceable = NULL;
		expect (from, items[j]);
		expect (to, "old");
		expect_count (dir, 2);
		g_free (dir);
		g_free (from);
		g_free (to);
	}
}

/* An existing directory is replaced even if something in there can't be
 * deleted, only that remains, with another name */
static void check_remaining_items (void)
{
	const Operation operations[] = {COPY, MOVE, LINK, RENAME};
	guint i;
	for (i = 0; i < G_N_ELEMENTS (operations); i++)
	{
		gchar *dir = g_strdup_printf ("%u", i);
		gchar *from = g_build_filename (dir, "from", NULL);
		gchar *to = g_build_filename (dir, "to", NULL);
		gchar *inner = g_build_filename (dir, "to", "inner", NULL);
		gchar *other = g_build_filename (dir, "to", "other", NULL);
		create (from, "new");
		create (inner, "old");
		create (other, "old");
		undeletable = "inner";
		g_assert_true (perform (operations[i], from, to));
		undeletable = NULL;
		expect (to, (operations[i] == LINK) ? "->from" : "new");
		gboolean moved = (operations[i] == MOVE || operations[i] == RENAME);
		expect (from, moved ? NULL : "new");
		expect_count (dir, moved ? 2 : 3);
		g_free (inner);
		inner = g_build_filename (dir, "to.tmp~1", NULL);
		expect_count (inner, 1);
		g_free (dir);
		g_free (from);
		g_free (to);
		g_free (inner);
		g_free (other);
	}
}

/* A program may run as its owner only if that's still the same one */
static void check_special_permissions (void)
{
	const gchar *programs[] = {"/usr/bin/su", "/bin/su", "/usr/bin/passwd",
		"/usr/bin/mount", "/bin/mount"};
	guint i;
	gchar *item = path ("one");
	create ("one", "text");
	g_assert_cmpint (g_chmod (item, 06750), ==, 0);
	g_free (item);
	g_assert_true (perform (COPY, "one", "two"));
	g_assert_cmpint (mode_of ("two"), ==, 06750);

	for (i = 0; i < G_N_ELEMENTS (programs); i++)
	{
		struct stat sb;
		if (g_stat (programs[i], &sb) == 0 && (sb.st_mode & S_ISUID)
			&& sb.st_uid != geteuid () && g_access (programs[i], R_OK) == 0)
		{
			item = path ("program");
			g_assert_true (e2_task_backend_copy ((gchar *) programs[i], item, E2_FTM_NORMAL));
			g_free (item);
			g_assert_cmpint (mode_of ("program"), ==, sb.st_mode & 0777);
			return;
		}
	}
	g_print ("there's no program with special permissions\n");
}

static gboolean watch_mode (const gchar *src, const gchar *dest, guint64 size, gpointer data)
{
	g_assert_cmpint (mode_of ("copy") & 077, ==, 0);
	g_assert_cmpint (mode_of ("copy/inner") & 077, ==, 0);
	++*(gint *) data;
	return TRUE;
}

/* Nobody else can look into the copy of a private directory at any time */
static void check_private_directory (void)
{
	gchar *item = path ("private");
	gint count = 0;
	create ("private/inner/file", "text");
	g_assert_cmpint (g_chmod (item, 0700), ==, 0);
	e2_fs_set_copy_monitor (watch_mode, &count);
	g_assert_true (perform (COPY, "private", "copy"));
	e2_fs_set_copy_monitor (NULL, NULL);
	g_assert_cmpint (count, >, 0);
	g_assert_cmpint (mode_of ("copy"), ==, 0700);
	g_assert_cmpint (mode_of ("copy/inner"), ==, 0755);
	g_free (item);
}

/* The original must remain if there's no complete copy */
static void check_incomplete_copy (void)
{
	create ("file", "text");
	create ("place", "*");
	foreign = "file";
	unstorable = "copy";
	g_assert_false (perform (COPY, "file", "place/copy"));
	expect_count ("place", 0);
	g_assert_false (perform (MOVE, "file", "place/copy"));
	expect ("file", "text");
	expect_count ("place", 0);
	unstorable = NULL;
	g_assert_true (perform (MOVE, "file", "place/copy"));
	expect ("file", NULL);
	expect ("place/copy", "text");
	foreign = NULL;
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"replacing an item with a long name", check_long_names},
	{"too long name", check_too_long_names},
	{"replacing items", check_replacing},
	{"replacing another name of the same file", check_same_file},
	{"impossible replacement", check_impossible_replacing},
	{"undeletable items in a directory", check_remaining_items},
	{"targets of copied links", check_link_targets},
	{"relative links", check_relative_links},
	{"special permissions", check_special_permissions},
	{"private directory", check_private_directory},
	{"incomplete copy", check_incomplete_copy},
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
