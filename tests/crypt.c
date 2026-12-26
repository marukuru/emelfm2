/* The crypt plugin: files are encrypted and decrypted, according to the settings
 * in its dialog, and nothing else gets lost. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_command.h"
#include "e2_filestore.h"
#include "e2_dialog.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
#include "e2_task.h"
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

static gint64 deadline;

/* Expects BGL closed, like all functions here */
static void pump (void)
{
	while (gtk_events_pending ())
		gtk_main_iteration ();
	OPENBGL
	g_usleep (3000);
	CLOSEBGL
}

static void set_deadline (void)
{
	deadline = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;
}

/* Stop with the text of the output pane */
static void fail (gint line, const gchar *condition)
{
	GtkTextIter start, end;
	gchar *text;
	gtk_text_buffer_get_bounds (app.tab.buffer, &start, &end);
	text = gtk_text_buffer_get_text (app.tab.buffer, &start, &end, FALSE);
	g_error ("line %d: %s, directory %s, output:\n%s", line, condition, curr_view->dir, text);
}

#define CHECK(condition) do { if (!(condition)) fail (__LINE__, #condition); } while (0)
#define WAIT_FOR(condition) do { set_deadline (); while (!(condition)) \
	{ if (g_get_monotonic_time () > deadline) fail (__LINE__, #condition); pump (); } } while (0)

static gboolean busy (ViewInfo *view)
{
	return g_atomic_int_get (&view->listcontrols.cd_working)
		|| g_atomic_int_get (&view->listcontrols.refresh_working);
}

static void configure (void)
{
	GtkTreeStore *store = GTK_TREE_STORE (e2_option_get_simple ("plugins")->ex.tree.model);
	gtk_tree_store_clear (store);
	gtk_tree_store_insert_with_values (store, NULL, NULL, -1,
		LOAD_COL, TRUE, MENU_COL, TRUE, LABEL_COL, "", ICON_COL, "", TIP_COL, "",
		FILE_COL, "e2p_crypt.so", PATH_COL, g_getenv ("E2_PLUGINS_DIR"), SIG_COL, "crypt", -1);
	e2_plugins_update_configured ();
}

static gchar *root;

/* A new directory for a check, which becomes the current one */
static gchar *new_dir (const gchar *name)
{
	gchar *path = g_build_filename (root, name, NULL);
	g_assert_cmpint (g_mkdir (path, 0700), ==, 0);
	return path;
}

static void change_dir (const gchar *path)
{
	gchar *wanted = g_strconcat (path, G_DIR_SEPARATOR_S, NULL);
	e2_pane_change_dir_literal (NULL, path);
	WAIT_FOR (!busy (curr_view) && !strcmp (curr_view->dir, wanted));
	g_free (wanted);
}

static void put (const gchar *dir, const gchar *name, const gchar *content, gssize length)
{
	gchar *path = g_build_filename (dir, name, NULL);
	CHECK (g_file_set_contents (path, content, length, NULL));
	g_free (path);
}

/* The content of a file, NULL if there isn't one */
static gchar *get (const gchar *dir, const gchar *name)
{
	gchar *path = g_build_filename (dir, name, NULL), *content = NULL;
	g_file_get_contents (path, &content, NULL, NULL);
	g_free (path);
	return content;
}

static gint compare_names (gconstpointer a, gconstpointer b)
{
	return strcmp (*(const gchar **) a, *(const gchar **) b);
}

/* Compare the names of all items in a directory, separated by "|" */
static void check_items (gint line, const gchar *dir, const gchar *expected)
{
	const gchar *name;
	GPtrArray *names = g_ptr_array_new ();
	GDir *handle = g_dir_open (dir, 0, NULL);
	if (handle == NULL)
		g_error ("line %d: %s is missing", line, dir);
	while ((name = g_dir_read_name (handle)) != NULL)
		g_ptr_array_add (names, g_strdup (name));
	g_dir_close (handle);
	g_ptr_array_sort (names, compare_names);
	g_ptr_array_add (names, NULL);
	gchar *all = g_strjoinv ("|", (gchar **) names->pdata);
	if (strcmp (all, expected))
	{
		gchar *message = g_strdup_printf ("%s has %s instead of %s", dir, all, expected);
		fail (line, message);
	}
	g_free (all);
	g_strfreev ((gchar **) g_ptr_array_free (names, FALSE));
}
#define ITEMS(dir, expected) check_items (__LINE__, dir, expected)
#define CONTENT(dir, name, expected) do { gchar *_c = get (dir, name); \
	if (g_strcmp0 (_c, expected)) fail (__LINE__, "content of " name); \
	g_free (_c); } while (0)

/* The newest visible dialog */
static GtkWidget *get_dialog (void)
{
	GList *windows = gtk_window_list_toplevels (), *item;
	GtkWidget *dialog = NULL;
	for (item = windows; item != NULL && dialog == NULL; item = item->next)
		if (GTK_IS_DIALOG (item->data) && gtk_widget_get_visible (item->data))
			dialog = item->data;
	g_list_free (windows);
	return dialog;
}

typedef struct
{
	const gchar *label;	//without mnemonic
	GtkWidget *found;
	GPtrArray *entries;
} Search;

static void search (GtkWidget *widget, Search *data)
{
	if (GTK_IS_ENTRY (widget))
		g_ptr_array_add (data->entries, widget);
	else if (GTK_IS_TOGGLE_BUTTON (widget))
	{
		gchar **parts = g_strsplit (gtk_button_get_label (GTK_BUTTON (widget)), "_", -1);
		gchar *label = g_strjoinv ("", parts);
		if (data->label != NULL && !strcmp (label, data->label))
			data->found = widget;
		g_free (label);
		g_strfreev (parts);
	}
	else if (GTK_IS_CONTAINER (widget))
		gtk_container_foreach (GTK_CONTAINER (widget), (GtkCallback) search, data);
}

/* Entries of the dialog, in the order of their packing */
enum { PASSWORD, CONFIRMATION, EN_SUFFIX, EN_NAME, DE_SUFFIX, DE_NAME, ENTRIES };

/* Run the action for all items, or only one. The options are "+label" to turn a
 * button on, "-label" to turn it off, "N=text" to fill entry N */
static void run (const gchar *dir, const gchar *item, gint response, const gchar *password, ...)
{
	va_list options;
	const gchar *option;
	GtkWidget *dialog;
	change_dir (dir);
	OPENBGL
	e2_action_run_simple_from ("panes.refresh", NULL, app.main_window);
	CLOSEBGL
	guint i;
	for (i = 0; i < 30; i++)
		pump ();
	WAIT_FOR (!busy (curr_view));
	if (item == NULL)
		gtk_tree_selection_select_all (curr_view->selection);
	else
	{
		GtkTreeIter iter;
		gboolean valid, found = FALSE;
		gtk_tree_selection_unselect_all (curr_view->selection);
		for (valid = gtk_tree_model_get_iter_first (curr_view->model, &iter); valid;
			valid = gtk_tree_model_iter_next (curr_view->model, &iter))
		{
			FileInfo *info;
			gtk_tree_model_get (curr_view->model, &iter, FINFO, &info, -1);
			if (!strcmp (info->filename, item))
			{
				gtk_tree_selection_select_iter (curr_view->selection, &iter);
				found = TRUE;
			}
		}
		if (!found)
			fail (__LINE__, item);
	}
	OPENBGL
	gboolean started = e2_action_run_simple_from ("file.crypt", NULL, curr_view->treeview);
	CLOSEBGL
	CHECK (started);
	WAIT_FOR ((dialog = get_dialog ()) != NULL);

	Search data = { NULL, NULL, g_ptr_array_new () };
	search (dialog, &data);
	g_assert_cmpuint (data.entries->len, ==, ENTRIES);
	va_start (options, password);
	while ((option = va_arg (options, const gchar *)) != NULL)
	{
		if (g_ascii_isdigit (*option))
		{
			gtk_entry_set_text (g_ptr_array_index (data.entries, *option - '0'), option + 2);
			continue;
		}
		g_ptr_array_set_size (data.entries, 0);
		data.found = NULL;
		data.label = option + 1;
		search (dialog, &data);
		if (data.found == NULL)
			fail (__LINE__, option);
		gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (data.found), *option == '+');
	}
	va_end (options);
	gtk_entry_set_text (g_ptr_array_index (data.entries, PASSWORD), password);
	gtk_entry_set_text (g_ptr_array_index (data.entries, CONFIRMATION), password);
	g_ptr_array_free (data.entries, TRUE);
	gtk_dialog_response (GTK_DIALOG (dialog), response);
}

static gboolean idle (void)
{
	return e2_command_count_running_tasks (TRUE, TRUE) == 0;
}

/* Wait for the end, without any question or message */
static void finish (gint line)
{
	set_deadline ();
	/* the dialog is destroyed by the task */
	while (!idle ())
	{
		if (g_get_monotonic_time () > deadline)
			fail (line, "the task ends");
		pump ();
	}
	if (get_dialog () != NULL)
		fail (line, "no dialog");
}
#define FINISH() finish (__LINE__)
#define ENCRYPT "+encrypt"
#define DECRYPT "+decrypt"

/* Every combination of the settings for the content of the file restores it */
static void check_contents (guint library)
{
	guint i, size;
	gchar *big = g_malloc (300001);
	for (i = 0; i < 300000; i++)
		big[i] = (gchar) (i % 7 == 0 ? g_random_int_range (1, 256) : 'a' + i / 1000 % 26);
	big[300000] = '\0';
	for (i = 0; i < 16; i++)
		/* the smallest file with only some of the settings */
		for (size = (i & 12) ? 1 : 0; size < 2; size++)
	{
		const gchar *content = (size == 0) ? "x" : big;
		gchar *name = g_strdup_printf ("contents %u %u %u", library, i, size);
		gchar *dir = new_dir (name);
		g_assert_true (e2_option_sel_set ("compress-library", library) >= 0);
		put (dir, "file", content, -1);
		run (dir, NULL, E2_RESPONSE_APPLY, "secret", ENCRYPT, "+append this to encrypted file name",
			(i & 1) ? "+compress" : "-compress", (i & 2) ? "+validate" : "-validate",
			(i & 4) ? "+store filename" : "-store filename", (i & 8) ? "+store properties" : "-store properties",
			"+backup", "+keep original", NULL);
		FINISH ();
		ITEMS (dir, "file|file.enc");
		gchar *path = g_build_filename (dir, "file", NULL);
		g_assert_cmpint (g_unlink (path), ==, 0);
		run (dir, "file.enc", E2_RESPONSE_APPLY, "secret", DECRYPT,
			(i & 4) ? "+decrypted file will have embedded name, if any" : "+strip this from end of decrypted file name",
			"+restore properties", NULL);
		FINISH ();
		ITEMS (dir, "file|file.enc");
		gchar *result = get (dir, "file");
		if (g_strcmp0 (result, content))
			fail (__LINE__, name);
		g_free (result);
		g_free (path);
		g_free (dir);
		g_free (name);
	}
	g_free (big);
}

static void check_lzo (void) { check_contents (0); }
static void check_gzip (void) { check_contents (1); }
static void check_bzip2 (void) { check_contents (2); }

/* The new file gets the name of the original one */
static void check_same (void)
{
	guint i;
	for (i = 0; i < 4; i++)
	{
		const gchar *backup = (i & 1) ? "+backup" : "-backup";
		const gchar *keep = (i & 2) ? "+keep original" : "-keep original";
		gchar *name = g_strdup_printf ("same %u", i);
		gchar *dir = new_dir (name);
		put (dir, "file", "content", -1);
		run (dir, NULL, E2_RESPONSE_APPLY, "secret", ENCRYPT, "+encrypted file will have same name",
			"+compress", "+validate", backup, keep, NULL);
		FINISH ();
		ITEMS (dir, (i & 2) ? "file|file-original" : "file");
		gchar *encrypted = get (dir, "file");
		CHECK (strcmp (encrypted, "content"));
		if (i & 2)
		{
			CONTENT (dir, "file-original", "content");
			gchar *path = g_build_filename (dir, "file-original", NULL);
			g_unlink (path);
			g_free (path);
		}
		run (dir, NULL, E2_RESPONSE_APPLY, "secret", DECRYPT, "+decrypted file will have same name",
			backup, keep, NULL);
		FINISH ();
		ITEMS (dir, (i & 2) ? "file|file-original" : "file");
		CONTENT (dir, "file", "content");
		if (i & 2)
			CONTENT (dir, "file-original", encrypted);
		g_free (encrypted);
		g_free (dir);
		g_free (name);
	}
}

/* Wiping the originals doesn't touch anything else, whatever their names are */
static void check_wiping (void)
{
	guint i;
	gchar *dir = new_dir ("wiping"), *inner = new_dir ("wiping/inner");
	put (inner, "zero", "", 0);	/* nothing to encrypt */
	for (i = 1; i < 256; i++)
	{
		gchar name[] = { (gchar) i, 'n', 'a', 'm', 'e', '\0' };
		if (i != G_DIR_SEPARATOR)
			put (inner, name, "content", -1);
	}
	run (dir, NULL, E2_RESPONSE_APPLY, "secret", ENCRYPT, "+append this to encrypted file name",
		"-compress", "+validate", "+backup", "-keep original", "+recurse directories", NULL);
	FINISH ();
	ITEMS (dir, "inner");
	CONTENT (inner, "zero", "");
	for (i = 1; i < 256; i++)
	{
		gchar name[] = { (gchar) i, 'n', 'a', 'm', 'e', '.', 'e', 'n', 'c', '\0' };
		if (i == G_DIR_SEPARATOR)
			continue;
		gchar *content = get (inner, name);
		if (content == NULL)
			fail (__LINE__, name);
		g_free (content);
		name[5] = '\0';
		CHECK ((content = get (inner, name)) == NULL);
	}
	/* there would be a question about this one */
	gchar *path = g_build_filename (inner, "zero", NULL);
	g_assert_cmpint (g_unlink (path), ==, 0);
	g_free (path);
	run (dir, NULL, E2_RESPONSE_APPLY, "secret", DECRYPT, "+strip this from end of decrypted file name",
		"-keep original", "+recurse directories", NULL);
	FINISH ();
	for (i = 1; i < 256; i++)
	{
		gchar name[] = { (gchar) i, 'n', 'a', 'm', 'e', '\0' };
		gchar *content = get (inner, name);
		if (i != G_DIR_SEPARATOR && g_strcmp0 (content, "content"))
			fail (__LINE__, name);
		g_free (content);
	}
	g_free (dir);
	g_free (inner);
}

/* Encrypt a file without validation and compression, return the result */
static guchar *make_encrypted (const gchar *dir, const gchar *name, const gchar *content,
	const gchar *store_name, gsize *length)
{
	guchar *result;
	gchar *path, *encname = g_strconcat (name, ".enc", NULL);
	put (dir, name, content, -1);
	run (dir, name, E2_RESPONSE_APPLY, "secret", ENCRYPT, "+append this to encrypted file name",
		"-compress", "-validate", store_name, "-store properties", "-keep original", NULL);
	FINISH ();
	ITEMS (dir, encname);
	path = g_build_filename (dir, encname, NULL);
	CHECK (g_file_get_contents (path, (gchar **) &result, length, NULL));
	g_free (path);
	g_free (encname);
	return result;
}

static void check_refused (const gchar *what, const gchar *password, const gchar *content, gsize length)
{
	GtkTextIter start, end;
	gsize length2;
	gchar *name = g_strdup_printf ("broken %s", what);
	gchar *dir = new_dir (name), *path = g_build_filename (dir, "file.enc", NULL), *content2;
	put (dir, "file.enc", content, length);
	gtk_text_buffer_set_text (app.tab.buffer, "", -1);
	run (dir, NULL, E2_RESPONSE_APPLY, password, DECRYPT, "+decrypted file will have embedded name, if any",
		"-keep original", NULL);
	FINISH ();
	ITEMS (dir, "file.enc");
	CHECK (g_file_get_contents (path, &content2, &length2, NULL));
	if (length != length2 || memcmp (content, content2, length))
		fail (__LINE__, name);
	gtk_text_buffer_get_bounds (app.tab.buffer, &start, &end);
	gchar *text = gtk_text_buffer_get_text (app.tab.buffer, &start, &end, FALSE);
	if (strstr (text, "Wrong password") == NULL)
		fail (__LINE__, name);
	g_free (text);
	g_free (content2);
	g_free (path);
	g_free (dir);
	g_free (name);
}

/* Files which are something else, or damaged, or encrypted with another password */
static void check_broken (void)
{
	/* the size of the data before the flags, and that with flags and checksum */
	enum { NONCE = 24, MINIMUM = 40 };
	const gsize sizes[] = { 1, 7, 8, 23, 24, 25, 32, 39, 40, 41, 48, 300, 1000 };
	const guchar flags[] = { 0x10, 0x40, 0x30, 0x60, 0x80 };
	guint i, j;
	gsize length;
	guchar *data, garbage[1000];
	gchar *dir = new_dir ("broken");
	g_random_set_seed (1);
	for (i = 0; i < sizeof (garbage); i++)
		garbage[i] = (guchar) g_random_int_range (1, 256);
	for (i = 0; i < G_N_ELEMENTS (sizes); i++)
	{
		gchar *what = g_strdup_printf ("garbage %u", (guint) sizes[i]);
		check_refused (what, "secret", (gchar *) garbage, sizes[i]);
		g_free (what);
	}

	data = make_encrypted (dir, "aaaaaaa", "content", "-store filename", &length);
	g_assert_cmpuint (length, ==, MINIMUM + 7);
	check_refused ("password", "wrong", (gchar *) data, length);
	check_refused ("end", "secret", (gchar *) data, MINIMUM - 1);
	/* with the right beginning */
	memcpy (garbage, data, NONCE);
	check_refused ("content", "secret", (gchar *) garbage, sizeof (garbage));
	/* other flags, for data which isn't there. A bit can be changed without
	 * the password, because the cipher only combines them. Not the one for only
	 * a name (0x20): the content is read as random bytes then, and those are a
	 * valid name if there happens to be a 0 */
	for (i = 0; i < G_N_ELEMENTS (flags); i++)
	{
		gchar *what = g_strdup_printf ("flags %x", flags[i]);
		data[NONCE] ^= flags[i];
		/* the content is the only data */
		check_refused (what, "secret", (gchar *) data, length);
		data[NONCE] ^= flags[i];
		g_free (what);
	}
	g_free (data);

	/* a stored name without an end, and nothing after it */
	gchar *other = new_dir ("broken name");
	data = make_encrypted (other, "aaaaaaa", "content", "+store filename", &length);
	g_assert_cmpuint (length, ==, MINIMUM + 8 + 7);
	data[NONCE + 8 + 7] ^= 'a';
	check_refused ("end of name", "secret", (gchar *) data, MINIMUM + 8);
	data[NONCE + 8 + 7] ^= 'a';

	/* a stored name which leads to somewhere else */
	for (j = 0; j < 7; j++)
		data[NONCE + 8 + j] ^= 'a' ^ "../evil"[j];
	put (other, "aaaaaaa.enc", (gchar *) data, length);
	run (other, NULL, E2_RESPONSE_APPLY, "secret", DECRYPT, "+decrypted file will have embedded name, if any",
		"+keep original", NULL);
	FINISH ();
	ITEMS (other, "aaaaaaa|aaaaaaa.enc");
	CONTENT (other, "aaaaaaa", "content");
	CONTENT (root, "evil", NULL);
	g_free (data);
	g_free (dir);
	g_free (other);
}

/* Permissions and dates of the original are restored */
static void check_properties (void)
{
	guint i;
	for (i = 0; i < 2; i++)
	{
		struct stat sb;
		struct utimbuf times = { 1000000000, 1100000000 };
		gchar *dir = new_dir (i ? "properties 1" : "properties 0");
		gchar *path = g_build_filename (dir, "file", NULL);
		put (dir, "file", "content", -1);
		g_assert_cmpint (g_chmod (path, 0751), ==, 0);
		g_assert_cmpint (g_utime (path, &times), ==, 0);
		run (dir, NULL, E2_RESPONSE_APPLY, "secret", ENCRYPT, "+append this to encrypted file name",
			"+compress", "+validate", "+store properties", "-keep original", NULL);
		FINISH ();
		ITEMS (dir, "file.enc");
		run (dir, NULL, E2_RESPONSE_APPLY, "secret", DECRYPT, "+strip this from end of decrypted file name",
			i ? "+restore properties" : "-restore properties", "-keep original", NULL);
		FINISH ();
		ITEMS (dir, "file");
		CONTENT (dir, "file", "content");
		g_assert_cmpint (g_stat (path, &sb), ==, 0);
		g_assert_cmpint (sb.st_mode & ALLPERMS, ==, i ? 0751 : 0600);
		CHECK ((sb.st_mtime == 1100000000) == (i == 1));
		g_free (path);
		g_free (dir);
	}
}

static void put_link (const gchar *dir, const gchar *name, const gchar *target)
{
	gchar *path = g_build_filename (dir, name, NULL);
	g_assert_cmpint (symlink (target, path), ==, 0);
	g_free (path);
}

/* The target of a link is processed, not the link, and nothing else is changed */
static void check_links (void)
{
	guint i;
	for (i = 0; i < 2; i++)
	{
		gchar *dir = new_dir (i ? "links 1" : "links 0");
		gchar *name = g_strconcat (i ? "links 1" : "links 0", "/target", NULL);
		gchar *target = new_dir (name), *link = g_build_filename (dir, "link", NULL);
		put (target, "file", "content", -1);
		put_link (dir, "link", "target/file");
		run (dir, "link", E2_RESPONSE_APPLY, "secret", ENCRYPT, i ?
			"+encrypted file will have same name" : "+append this to encrypted file name",
			"+through links", "-backup", "-keep original", NULL);
		FINISH ();
		ITEMS (dir, "link|target");
		ITEMS (target, i ? "file" : "file.enc");
		CHECK (g_file_test (link, G_FILE_TEST_IS_SYMLINK));
		g_free (link);

		/* a directory by a link */
		put_link (dir, "directory", "target");
		put_link (target, "missing", "nowhere");
		put (target, "other", "content", -1);
		run (dir, "directory", E2_RESPONSE_APPLY, "secret", ENCRYPT, "+append this to encrypted file name",
			"+through links", "+recurse directories", "-backup", "+keep original", NULL);
		FINISH ();
		ITEMS (dir, "directory|link|target");
		ITEMS (target, i ? "file|file.enc|missing|other|other.enc" :
			"file.enc|file.enc.enc|missing|other|other.enc");
		g_free (target);
		g_free (name);
		g_free (dir);
	}

	/* permissions of a directory are changed only as long as needed, and it
	 * doesn't matter that the target of a link has gone before */
	struct stat sb;
	gchar *dir = new_dir ("links 2"), *inner = new_dir ("links 2/inner"),
		*deeper = new_dir ("links 2/inner/deeper");
	put (deeper, "file", "content", -1);
	put_link (deeper, "alias", "file");
	put (inner, "file", "content", -1);
	g_assert_cmpint (g_chmod (deeper, 0555), ==, 0);
	run (dir, NULL, E2_RESPONSE_APPLY, "secret", ENCRYPT, "+append this to encrypted file name",
		"+through links", "+recurse directories", "-backup", "-keep original", NULL);
	FINISH ();
	ITEMS (inner, "deeper|file.enc");
	ITEMS (deeper, "alias|file.enc");
	g_assert_cmpint (g_stat (deeper, &sb), ==, 0);
	g_assert_cmpint (sb.st_mode & ALLPERMS, ==, 0555);
	g_free (deeper);
	g_free (inner);
	g_free (dir);
}

static guint questions;
static gint answer;

/* Answer the question about an existing file, whose dialog is newer */
static gboolean give_answer (gpointer unused)
{
	CLOSEBGL
	GtkWidget *dialog = get_dialog ();
	if (dialog != NULL && !strcmp (gtk_window_get_title (GTK_WINDOW (dialog)), "Overwrite confirmation"))
	{
		questions++;
		gtk_dialog_response (GTK_DIALOG (dialog), answer);
		gtk_widget_hide (dialog);
	}
	OPENBGL
	return TRUE;
}

/* Other items which have the name of the new file */
static void check_names (void)
{
	guint timer = g_timeout_add (100, give_answer, NULL);
	gchar long_name[256], *kept;

	/* keep the existing file, or replace it, after one question */
	gchar *dir = new_dir ("names 0");
	put (dir, "file", "content", -1);
	put (dir, "file.enc", "existing", -1);
	e2_option_bool_set ("confirm-overwrite", TRUE);
	questions = 0;
	answer = GTK_RESPONSE_NO;
	run (dir, "file", E2_RESPONSE_APPLY, "secret", ENCRYPT, "+append this to encrypted file name",
		"+store filename", "-backup", "-keep original", NULL);
	FINISH ();
	g_assert_cmpuint (questions, ==, 1);
	ITEMS (dir, "file|file.enc");
	CONTENT (dir, "file", "content");
	CONTENT (dir, "file.enc", "existing");
	questions = 0;
	answer = GTK_RESPONSE_YES;
	run (dir, "file", E2_RESPONSE_APPLY, "secret", ENCRYPT, NULL);
	FINISH ();
	g_assert_cmpuint (questions, ==, 1);
	ITEMS (dir, "file.enc");
	put (dir, "file", "existing", -1);
	questions = 0;
	answer = GTK_RESPONSE_NO;
	run (dir, "file.enc", E2_RESPONSE_APPLY, "secret", DECRYPT, "+decrypted file will have embedded name, if any",
		"-backup", "-keep original", NULL);
	FINISH ();
	g_assert_cmpuint (questions, ==, 1);
	ITEMS (dir, "file|file.enc");
	CONTENT (dir, "file", "existing");
	/* without question if there's a backup */
	questions = 0;
	run (dir, "file.enc", E2_RESPONSE_APPLY, "secret", DECRYPT, "+backup", NULL);
	FINISH ();
	g_assert_cmpuint (questions, ==, 0);
	ITEMS (dir, "file|file-original");
	CONTENT (dir, "file", "content");
	CONTENT (dir, "file-original", "existing");
	g_free (dir);

	/* a directory isn't replaced */
	gchar *inner;
	dir = new_dir ("names 1");
	inner = new_dir ("names 1/file.enc");
	put (inner, "important", "", 0);
	put (dir, "file", "content", -1);
	e2_option_bool_set ("confirm-overwrite", FALSE);
	run (dir, "file", E2_RESPONSE_APPLY, "secret", ENCRYPT, "+append this to encrypted file name",
		"-backup", "-keep original", NULL);
	FINISH ();
	ITEMS (dir, "file|file.enc");
	ITEMS (inner, "important");
	g_free (inner);
	g_free (dir);

	/* nothing remains of the name without the suffix, so that isn't changed */
	dir = new_dir ("names 2");
	put (dir, "file", "content", -1);
	run (dir, "file", E2_RESPONSE_APPLY, "secret", ENCRYPT, "+encrypted file will have same name",
		"-backup", "-keep original", NULL);
	FINISH ();
	run (dir, "file", E2_RESPONSE_APPLY, "secret", DECRYPT, "+strip this from end of decrypted file name",
		"4=file", "-backup", "-keep original", NULL);
	FINISH ();
	ITEMS (dir, "file");
	CONTENT (dir, "file", "content");
	g_free (dir);

	/* the longest name, which can't get a suffix */
	dir = new_dir ("names 3");
	memset (long_name, 'x', 255);
	long_name[255] = '\0';
	gchar *path = g_build_filename (dir, long_name, NULL);
	FILE *file = fopen (path, "w");	/* the function in put() needs a longer name */
	g_assert_nonnull (file);
	fputs ("content", file);
	fclose (file);
	g_free (path);
	run (dir, NULL, E2_RESPONSE_APPLY, "secret", ENCRYPT, "+encrypted file will have same name",
		"+keep original", NULL);
	FINISH ();
	kept = g_strdup_printf ("%.246s-original", long_name);
	gchar *both = g_strconcat (kept, "|", long_name, NULL);
	ITEMS (dir, both);
	CHECK (g_file_get_contents (path = g_build_filename (dir, kept, NULL), &inner, NULL, NULL));
	g_assert_cmpstr (inner, ==, "content");
	g_free (inner);
	g_free (path);
	g_free (both);
	g_free (kept);
	g_free (dir);
	g_source_remove (timer);
}

/* A file from version 0.9.1.2 can still be decrypted */
static void check_former (void)
{
	const gchar *text =
		"wAuGYXYFV/9DohA/KboDKV4yUmsAAAAAbQofnmIoWsvtuseJcZiWkK5B/cD77mFq4mk9mZWH60a2"
		"5DTSNTxHs0KAar/qI2+s192tQk0iIPq0zzvnxNfAw3Stxe81U87lLtQnyw==";
	gsize length;
	guchar *data = g_base64_decode (text, &length);
	gchar *dir = new_dir ("former");
	put (dir, "file.enc", (gchar *) data, length);
	run (dir, NULL, E2_RESPONSE_APPLY, "secret", DECRYPT, "+decrypted file will have embedded name, if any",
		"-keep original", NULL);
	FINISH ();
	ITEMS (dir, "former name");
	CONTENT (dir, "former name", "content from a former version, version, version");
	g_free (data);
	g_free (dir);
}

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (&app.pane1.view) || busy (&app.pane2.view))
		return TRUE;
	const struct { const gchar *name; void (*check) (void); } checks[] = {
		{ "LZO", check_lzo }, { "GZIP", check_gzip }, { "BZIP2", check_bzip2 }, { "same names", check_same }, { "wiping", check_wiping },
		{ "broken", check_broken }, { "properties", check_properties }, { "links", check_links },
		{ "names", check_names }, { "former version", check_former },
	};
	const gchar *wanted = g_getenv ("E2_CRYPT_CHECK");
	guint i;
	CLOSEBGL
	root = g_strndup (curr_view->dir, strlen (curr_view->dir) - 1);
	configure ();
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
		if (wanted == NULL || !strcmp (wanted, checks[i].name))
			checks[i].check ();
	g_print ("crypt checks passed\n");
	OPENBGL
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
