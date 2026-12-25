/* The find plugin: what is found, and the course of a search */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_dialog.h"
#include "e2_filestore.h"
#include "e2_option.h"
#include "e2_option_tree.h"
#include "e2_plugins.h"
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static gint64 deadline;

/* Expects BGL closed, like all functions here */
static void pump (void)
{
	while (gtk_events_pending ())
		gtk_main_iteration ();
	OPENBGL
	g_usleep (2000);
	CLOSEBGL
}

/* Stop with the text of the output pane */
static void fail (gint line, const gchar *condition, const gchar *detail)
{
	GtkTextIter start, end;
	gchar *text;
	gtk_text_buffer_get_bounds (app.tab.buffer, &start, &end);
	text = gtk_text_buffer_get_text (app.tab.buffer, &start, &end, FALSE);
	g_error ("line %d: %s, %s, output:\n%s", line, condition, detail, text);
}

static const gchar *current = "start";
#define CHECK(condition) do { if (!(condition)) fail (__LINE__, #condition, current); } while (0)
#define WAIT_FOR(condition) do { \
	deadline = g_get_monotonic_time () + 8 * G_TIME_SPAN_SECOND; \
	while (!(condition)) \
	{ \
		if (g_get_monotonic_time () > deadline) \
			fail (__LINE__, #condition, current); \
		pump (); \
	} } while (0)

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
		FILE_COL, "e2p_find.so", PATH_COL, g_getenv ("E2_PLUGINS_DIR"), SIG_COL, "find", -1);
	e2_plugins_update_configured ();
}

static GtkWidget *find_widget (GtkWidget *widget, const gchar *text, GType type)
{
	GtkWidget *found = NULL;
	if (GTK_IS_LABEL (widget) && (g_str_has_suffix (text, "*") ?
		!strncmp (gtk_label_get_text (GTK_LABEL (widget)), text, strlen (text) - 1):
		!strcmp (gtk_label_get_text (GTK_LABEL (widget)), text)))
		found = (type == GTK_TYPE_LABEL) ? widget : gtk_widget_get_ancestor (widget, type);
	else if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && found == NULL; child = child->next)
			found = find_widget (child->data, text, type);
		g_list_free (children);
	}
	return found;
}

/* The visible dialog which contains a text */
static GtkWidget *find_dialog (const gchar *text)
{
	GList *windows = gtk_window_list_toplevels (), *item;
	GtkWidget *found = NULL;
	for (item = windows; item != NULL && found == NULL; item = item->next)
		if (GTK_IS_DIALOG (item->data) && gtk_widget_get_visible (item->data)
			&& find_widget (item->data, text, GTK_TYPE_LABEL) != NULL)
			found = item->data;
	g_list_free (windows);
	return found;
}

/* Is the display's lock available for others ? */
static gpointer try_lock (gpointer data)
{
	CLOSEBGL
	OPENBGL
	g_atomic_int_set ((gint *) data, 1);
	return NULL;
}

static void check_lock (void)
{
	static gint done;
	g_atomic_int_set (&done, 0);
	g_thread_unref (g_thread_new ("lock", try_lock, &done));
	WAIT_FOR (g_atomic_int_get (&done));
}

static void close_window (GtkWidget *dialog)
{
	GdkEvent *event = gdk_event_new (GDK_DELETE);
	event->any.window = g_object_ref (gtk_widget_get_window (dialog));
	gtk_main_do_event (event);
	gdk_event_free (event);
}

#define MAIN "Find items:"

static GtkWidget *get_button (const gchar *text)
{
	GtkWidget *found = find_dialog (MAIN);
	return (found != NULL) ? find_widget (found, text, GTK_TYPE_BUTTON) : NULL;
}

static GtkWidget *find_type (GtkWidget *widget, GType type, guint *index)
{
	GtkWidget *found = NULL;
	if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type)
		&& (type != GTK_TYPE_ENTRY || !GTK_IS_SPIN_BUTTON (widget)))
		return ((*index)-- == 0) ? widget : NULL;
	if (GTK_IS_CONTAINER (widget) && !(type == GTK_TYPE_ENTRY && GTK_IS_NOTEBOOK (widget)))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && found == NULL; child = child->next)
			found = find_type (child->data, type, index);
		g_list_free (children);
	}
	return found;
}

static GtkWidget *get_widget (GtkWidget *parent, GType type, guint index)
{
	GtkWidget *found = find_type (parent, type, &index);
	CHECK (found != NULL);
	return found;
}

/* The page of the notebook which has a certain label */
static GtkWidget *get_page (const gchar *name)
{
	gint i;
	GtkNotebook *book = GTK_NOTEBOOK (get_widget (find_dialog (MAIN), GTK_TYPE_NOTEBOOK, 0));
	for (i = 0; i < gtk_notebook_get_n_pages (book); i++)
	{
		GtkWidget *page = gtk_notebook_get_nth_page (book, i);
		if (!strcmp (gtk_notebook_get_tab_label_text (book, page), name))
			return page;
	}
	fail (__LINE__, name, current);
	return NULL;
}

static void set_option (GtkWidget *parent, const gchar *text, gboolean state)
{
	GtkWidget *button = find_widget (parent, text, GTK_TYPE_TOGGLE_BUTTON);
	if (button == NULL)
		fail (__LINE__, text, current);
	gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (button), state);
}

static void set_text (const gchar *page, guint index, const gchar *text)
{
	gtk_entry_set_text (GTK_ENTRY (get_widget (get_page (page), GTK_TYPE_ENTRY, index)), text);
}

/* The options are like "page/label|page/label" */
static void set_options (const gchar *options)
{
	gchar **names = g_strsplit (options, "|", -1), **name;
	for (name = names; *name != NULL; name++)
		if (**name != '\0')
		{
			gchar *label = strchr (*name, '/');
			*label++ = '\0';
			set_option ((**name == '\0') ? find_dialog (MAIN) : get_page (*name), label, TRUE);
		}
	g_strfreev (names);
}

static void open_dialog (void)
{
	if (find_dialog (MAIN) == NULL)
	{
		OPENBGL
		e2_action_run_simple_from ("command.detfind", NULL, app.main_window);
		CLOSEBGL
		WAIT_FOR (find_dialog (MAIN) != NULL && gtk_widget_get_mapped (find_dialog (MAIN)));
		pump ();
	}
}

static void close_dialog (void)
{
	if (find_dialog (MAIN) != NULL)
		gtk_dialog_response (GTK_DIALOG (find_dialog (MAIN)), GTK_RESPONSE_CLOSE);
	WAIT_FOR (find_dialog (MAIN) == NULL);
}

static gboolean is_idle (void)
{
	return find_dialog (MAIN) == NULL || gtk_widget_get_sensitive (get_button ("Find"));
}

static gchar *root (const gchar *name)
{
	return g_build_filename (g_getenv ("E2_FIND_TEST"), name, NULL);
}

static void run (const gchar *command)
{
	gint status = -1;
	gchar *arguments[] = {"sh", "-ec", (gchar *) command, NULL};
	CHECK (g_spawn_sync (g_getenv ("E2_FIND_TEST"), arguments, NULL, G_SPAWN_SEARCH_PATH,
		NULL, NULL, NULL, NULL, &status, NULL));
	if (status != 0)
		fail (__LINE__, command, current);
}

/* Start with the default options for everything but the start directory */
static void prepare (const gchar *directory)
{
	open_dialog ();
	gtk_button_clicked (GTK_BUTTON (get_button ("Clear")));
	set_option (find_dialog (MAIN), "in directory", TRUE);
	gchar *path = root (directory);
	gtk_entry_set_text (GTK_ENTRY (get_widget (find_dialog (MAIN), GTK_TYPE_ENTRY, 0)), path);
	g_free (path);
}

static void start (void)
{
	gtk_text_buffer_set_text (app.tab.buffer, "", -1);
	gtk_button_clicked (GTK_BUTTON (get_button ("Find")));
	pump ();
}

static gint compare (gconstpointer a, gconstpointer b)
{
	return strcmp (*(const gchar **) a, *(const gchar **) b);
}

static gchar *get_output (void)
{
	GtkTextIter first, last;
	gtk_text_buffer_get_bounds (app.tab.buffer, &first, &last);
	return gtk_text_buffer_get_text (app.tab.buffer, &first, &last, FALSE);
}

/* The sorted names of the items found, relative to the start directory, and other
  messages with a ! before them */
static gchar *get_found (const gchar *directory)
{
	GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
	gchar *text = get_output (), **lines = g_strsplit (text, "\n", -1), **line;
	gchar *path = root (directory);
	for (line = lines; *line != NULL; line++)
	{
		if (g_str_has_prefix (*line, path))
			g_ptr_array_add (names, g_strdup (((*line)[strlen (path)] == '/') ?
				*line + strlen (path) + 1 : "."));
		else if (**line != '\0' && strcmp (*line, "-- end-of-output --"))
			g_ptr_array_add (names, g_strconcat ("!", *line, NULL));
	}
	g_ptr_array_sort (names, compare);
	g_ptr_array_add (names, NULL);
	gchar *joined = g_strjoinv ("|", (gchar **) names->pdata);
	g_ptr_array_free (names, TRUE);
	g_strfreev (lines);
	g_free (path);
	g_free (text);
	return joined;
}

/* Several differences are reported at once */
static gboolean wrong;

static void expect (const gchar *directory, const gchar *expected)
{
	start ();
	WAIT_FOR (is_idle ());
	gchar *found = get_found (directory);
	if (strcmp (found, expected))
	{
		g_printerr ("%s: \"%s\" instead of \"%s\"\n", current, found, expected);
		wrong = TRUE;
	}
	g_free (found);
	check_lock ();
}

typedef struct
{
	const gchar *options, *text, *expected;
} Case;

static void run_cases (const gchar *directory, const gchar *page, const Case *cases, guint count)
{
	guint i;
	for (i = 0; i < count; i++)
	{
		current = g_strdup_printf ("%s \"%s\" %s", page, cases[i].text, cases[i].options);
		prepare (directory);
		set_options (cases[i].options);
		if (*cases[i].text != '\0')
			set_text (page, 0, cases[i].text);
		expect (directory, cases[i].expected);
	}
}
#define RUN(directory, page, cases) run_cases (directory, page, cases, G_N_ELEMENTS (cases))

static void check_names (void)
{
	static const Case cases[] =
	{
		{"", "foo.txt", "foo.txt|sub/foo.txt"},
		{"", "*.txt", ".txt|bar.txt|foo.txt|sub/foo.txt"},
		{"", "b?r.txt", "bar.txt"},
		{"", "FOO.TXT", ""},
		{"name/ignore case", "FOO.TXT", "foo.txt|sub/foo.txt"},
		{"name/ignore case", "F*.TXT", "foo.txt|sub/foo.txt"},
		{"name/ignore case", "\303\204rger", "\303\204RGER|\303\244rger"},
		{"name/ignore case", "\303\204*", "\303\204RGER|\303\244rger"},
		{"name/is like", ".txt", ".txt|bar.txt|foo.txt|sub/foo.txt"},
		{"name/is like", "ooba", "xfoobarx"},
		{"name/is like", "repord", "Report.x"},
		{"name/is like|name/ignore case", "PORT", "Report.x"},
		{"name/is like", "a[r].t", ""},
		{"name/is like", "f*.txt", "foo.txt|sub/foo.txt"},
		{"name/matches this regex", "(foo|bar)\\.txt", "bar.txt|foo.txt|sub/foo.txt"},
		{"name/matches this regex", "bar|foo", "bar.txt|foo.txt|sub/foo.txt"},
		{"name/matches this regex", "^b.*t$", "bar.txt|baz.text"},
		{"name/matches this regex|name/ignore case", "BAR", "bar.txt"},
		{"/Recurse subdirectories", "foo*", "foo.txt|sub/foo.txt"},
	};
	run ("mkdir -p names/sub; cd names; touch Report.x .txt foo.txt bar.txt baz.text sub/foo.txt xfoobarx "
		"\303\204RGER \303\244rger \"$(printf 'x\\377y')\"");
	RUN ("names", "name", cases);

	current = "not recursive";
	prepare ("names");
	set_option (find_dialog (MAIN), "Recurse subdirectories", FALSE);
	set_text ("name", 0, "foo.txt");
	expect ("names", "foo.txt");
}

static void check_contents (void)
{
	static const Case cases[] =
	{
		{"", "linux", "1|sub/1"},
		{"", "LINUX", ""},
		{"content/ignore case", "LINUX", "1|sub/1"},
		{"", "a+b", "2"},
		{"", "(x)", "2"},
		{"", "$5", "2"},
		{"", "[z]", "2"},
		{"", "{1}", "2"},
		{"", "^|", "2"},
		{"", "\\n", "2"},
		{"", "li*ux", "1|sub/1"},
		{"", "li???ux", ""},
		{"", "l?nux", "1|sub/1"},
		{"", "-e", "2"},
		{"", "it's", "2"},
		{"", "\\*", ""},
		{"", "a?b", "2|3"},
		{"", "a\\?b", ""},
		{"content/is like", "a+", "2"},
		{"content/is like", "*linux*", "1|sub/1"},
		{"content/matches this regex", "a\\+b|linux", "1|2|sub/1"},
	};
	run ("mkdir -p contents/sub; cd contents; echo 'use linux' >1; cp 1 sub/1; mkfifo fifo; "
		"printf '%s\\n' 'a+b (x) $5 [z] {1} ^| \\n -e it'\"'\"s >2; echo aab >3");
	RUN ("contents", "content", cases);
}

static void check_types (void)
{
	static const Case cases[] =
	{
		{"type/regular", "", "file|sub/file"},
		{"type/directory", "", ".|sub"},
		{"type/fifo", "", "fifo"},
		{"type/regular|type/fifo", "", "fifo|file|sub/file"},
		{"type/are not|type/regular|type/directory", "", "fifo"},
	};
	static const Case links[] =
	{
		{"type/symbolic link", "", "broken|dirlink|link"},
		{"type/regular", "", "dirlink/file|dirlink/target|link|target"},
		{"type/are not|type/regular|type/directory", "", "broken"},
		{"type/are not|type/symbolic link", "", ".|dirlink/file|dirlink/target|target"},
	};
	static const Case physical[] =
	{
		{"type/symbolic link", "", "broken|dirlink|link"},
		{"type/regular", "", "target"},
		{"type/are not|type/regular", "", ".|broken|dirlink|link"},
	};
	guint i;
	run ("mkdir -p types/sub links targets; cd types; touch file sub/file; mkfifo fifo; "
		"cd ../links; touch target; ln -s target link; ln -s nowhere broken; ln -s ../targets dirlink; "
		"touch ../targets/file ../targets/target");
	RUN ("types", "type", cases);
	RUN ("links", "type", links);
	for (i = 0; i < G_N_ELEMENTS (physical); i++)
	{
		current = g_strdup_printf ("%s, links not followed", physical[i].options);
		prepare ("links");
		set_option (find_dialog (MAIN), "Include linked subdirectories", FALSE);
		set_options (physical[i].options);
		expect ("links", physical[i].expected);
	}
	current = "two criteria";
	prepare ("types");
	set_options ("type/regular");
	set_text ("name", 0, "fi*");
	expect ("types", "file|sub/file");
	current = "any type";
	prepare ("types");
	set_text ("name", 0, "*[ub]*");
	expect ("types", "sub");
	set_option (find_dialog (MAIN), "Recurse subdirectories", FALSE);
	expect ("types", "sub");
}

static void set_time (const gchar *page, gint day, gint month, gint year, gint hour, gint minute)
{
	gint values[] = {month, year, day, hour, minute}, places[] = {1, 2, 0, 3, 4};
	guint i;
	for (i = 0; i < G_N_ELEMENTS (values); i++)
		gtk_spin_button_set_value (GTK_SPIN_BUTTON (get_widget (get_page (page),
			GTK_TYPE_SPIN_BUTTON, places[i])), values[i]);
}

static void check_times (void)
{
	static const struct
	{
		const gchar *page, *options, *expected;
	} cases[] =
	{
		{"save", "save/before:", "a/1"},
		{"save", "save/on/at:", "a/2|a/3"},
		{"save", "save/after:", "a|a/4|a/5"},
		{"save", "save/before:|save/on/at:", "a/1|a/2|a/3"},
		{"save", "save/after:|save/on/at:", "a|a/2|a/3|a/4|a/5"},
		{"save", "save/during the preceding:", "a|a/5"},
		{"access", "access/before:", "a/1"},
		{"access", "access/on/at:", "a/2|a/3"},
		{"property", "property/before:", ""},
		{"property", "property/after:", "a|a/1|a/2|a/3|a/4|a/5"},
	};
	guint i;
	run ("mkdir -p times/a; cd times/a; touch 1 2 3 4 5; touch -d '2020-02-29 09:59:59' 1; "
		"touch -d '2020-02-29 10:00:00' 2; touch -d '2020-02-29 10:00:59' 3; touch -d '2020-02-29 10:01:00' 4");
	for (i = 0; i < G_N_ELEMENTS (cases); i++)
	{
		current = cases[i].options;
		prepare ("times");
		set_options (cases[i].options);
		set_time (cases[i].page, 29, 2, 2020, 10, 0);
		if (strstr (cases[i].options, "preceding") != NULL)
			set_text (cases[i].page, 0, "2");
		/* reading a directory may change its time of access */
		if (!strcmp (cases[i].page, "access"))
			set_options ("type/regular");
		set_text ("name", 0, "?");
		expect ("times", cases[i].expected);
	}
}

static void check_sizes (void)
{
	static const Case cases[] =
	{
		{"type/regular", "1024", "0|1023"},
		{"type/regular|size/equal to:", "1024", "0|1023|1024"},
		{"type/regular|size/more than", "1024", "1025|1536|1572864"},
		{"type/regular|size/more than|size/equal to:", "1024", "1024|1025|1536|1572864"},
		{"type/regular|size/kbytes", "1", "0|1023"},
		{"type/regular|size/kbytes|size/more than", "1.25", "1536|1572864"},
		{"type/regular|size/Mbytes|size/more than", "1.25", "1572864"},
		{"type/regular|size/Mbytes|size/more than", "1,25", "1572864"},
	};
	run ("mkdir sizes; cd sizes; for i in 0 1023 1024 1025 1536 1572864; do truncate -s $i $i; done");
	RUN ("sizes", "size", cases);
	current = "equal size";
	prepare ("sizes");
	set_text ("size", 0, "1536");
	set_option (get_page ("size"), "less than:", FALSE);
	set_options ("size/equal to:");
	expect ("sizes", "1536");
}

static void check_permissions (void)
{
	static const Case cases[] =
	{
		{"type/regular|permission/are|permission/owner read|permission/group read", "", "440"},
		{"type/regular|permission/owner execute", "", "4755|700"},
		{"type/regular|permission/exclude|permission/group read|permission/owner execute", "", "600"},
		{"type/regular|permission/setuid", "", "4755"},
	};
	run ("mkdir permissions; cd permissions; touch 600 440 700 4755; for i in *; do chmod $i $i; done");
	RUN ("permissions", "permission", cases);
}

static void check_owners (void)
{
	gchar *id = g_strdup_printf ("%u", (guint) getuid ()), *group = g_strdup_printf ("%u", (guint) getgid ());
	run ("mkdir owners; touch owners/1");
	current = "current user";
	prepare ("owners");
	set_text ("name", 0, "?");
	set_options ("owners/specific user id|owners/current user's uid");
	expect ("owners", "1");
	current = "unregistered user, after the current user was chosen";
	set_options ("owners/unregistered user");
	expect ("owners", "");
	current = "root";
	set_options ("owners/specific user id|owners/this user id");
	set_text ("owners", 0, "root");
	expect ("owners", (getuid () == 0) ? "1" : "");
	current = "number of the user";
	set_text ("owners", 0, id);
	expect ("owners", "1");
	current = "current group";
	set_options ("owners/any user id|owners/specific group id|owners/current user's gid");
	expect ("owners", "1");
	current = "unregistered group, after the current group was chosen";
	set_options ("owners/unregistered group");
	expect ("owners", "");
	current = "number of the group";
	set_options ("owners/specific group id|owners/this group id");
	set_text ("owners", 1, group);
	expect ("owners", "1");
	g_free (id);
	g_free (group);
}

static void check_mimetypes (void)
{
	static const Case cases[] =
	{
		{"type/regular", "pdf", "1.pdf"},
		{"type/regular", "application/pdf", "1.pdf"},
		{"type/regular", "text", "2.txt"},
		{"type/regular", "text/", "2.txt"},
		{"type/regular", "text/*", "2.txt"},
		{"type/regular", "*/pdf", "1.pdf"},
		{"type/regular", "video", ""},
	};
	run ("mkdir types2; cd types2; printf '%%PDF-1.4\\n1 0 obj\\n' > 1.pdf; echo plain text > 2.txt; mkfifo 3");
	RUN ("types2", "mime", cases);
	current = "only the type";
	prepare ("types2");
	set_text ("mime", 0, "application/pdf");
	expect ("types2", "1.pdf");
}

/* Searching doesn't depend on being allowed to write, and doesn't change anything */
static void check_protected (void)
{
	struct stat before, after;
	gchar *path = root ("protected/sub");
	run ("mkdir -p protected/sub protected/closed; touch protected/sub/x protected/closed/x; "
		"chmod 555 protected/sub; chmod 0 protected/closed");
	CHECK (stat (path, &before) == 0);
	current = "protected directories";
	prepare ("protected");
	set_options ("type/directory");
	expect ("protected", ".|closed|sub");
	set_text ("name", 0, "?");
	set_option (get_page ("type"), "directory", FALSE);
	expect ("protected", "closed/x|sub/x");
	CHECK (stat (path, &after) == 0);
	CHECK (before.st_ctim.tv_sec == after.st_ctim.tv_sec && before.st_ctim.tv_nsec == after.st_ctim.tv_nsec);
	g_free (path);
	path = root ("protected/closed");
	CHECK (stat (path, &after) == 0 && (after.st_mode & 0777) == 0);
	g_free (path);
	if (g_file_test ("/proc/1/fd", G_FILE_TEST_EXISTS) && getuid () != 0)
	{
		current = "directory of another user";
		prepare ("protected");
		gtk_entry_set_text (GTK_ENTRY (get_widget (find_dialog (MAIN), GTK_TYPE_ENTRY, 0)), "/proc/1");
		set_text ("name", 0, "fd");
		start ();
		WAIT_FOR (is_idle ());
		gchar *text = get_output ();
		CHECK (strstr (text, "/proc/1/fd\n") != NULL && strstr (text, "Cannot") == NULL);
		g_free (text);
	}
}

/* A search which can't be done as desired isn't started, the user is told why */
static void check_invalid (void)
{
	static const struct
	{
		const gchar *options, *page, *text;
	} cases[] =
	{
		{"name/matches this regex", "name", "(a"},
		{"content/matches this regex", "content", "(a"},
		{"", "name", "%f"},
		{"", "size", "big"},
		{"owners/specific user id|owners/this user id", "owners", "no such user"},
		{"save/during the preceding:", "save", "x"},
		{"", "name", ""},
	};
	guint i;
	run ("mkdir invalid; touch invalid/x");
	for (i = 0; i < G_N_ELEMENTS (cases); i++)
	{
		current = g_strdup_printf ("invalid %s \"%s\"", cases[i].page, cases[i].text);
		prepare ("invalid");
		if (*cases[i].text != '\0')
			set_options ("type/regular");
		set_options (cases[i].options);
		set_text (cases[i].page, 0, cases[i].text);
		start ();
		WAIT_FOR (is_idle ());
		gchar *found = get_found ("invalid");
		if (*found != '!' || strchr (found, '|') != NULL)
		{
			g_printerr ("%s: \"%s\" instead of a message\n", current, found);
			wrong = TRUE;
		}
		g_free (found);
		check_lock ();
	}
}

static void check_places (void)
{
	static const gchar *invalid[] = {"", "  ", "/nonexistent/place"};
	guint i;
	gchar *path = root ("one"), *text;
	run ("touch one/here two/here; mkdir one/below; touch one/below/here");
	OPENBGL
	e2_action_run_simple_from ("panes.refresh", NULL, app.main_window);
	CLOSEBGL
	for (i = 0; i < G_N_ELEMENTS (invalid); i++)
	{
		current = g_strdup_printf ("start directory \"%s\"", invalid[i]);
		prepare ("one");
		gtk_entry_set_text (GTK_ENTRY (get_widget (find_dialog (MAIN), GTK_TYPE_ENTRY, 0)), invalid[i]);
		set_text ("name", 0, "here");
		start ();
		WAIT_FOR (is_idle ());
		check_lock ();
		text = get_found ("one");
		CHECK (*text == '!');
		g_free (text);
	}
	current = "active directory";
	set_option (find_dialog (MAIN), "in active directory", TRUE);
	expect ("one", "below/here|here");
	current = "other directory";
	set_option (find_dialog (MAIN), "in other directory", TRUE);
	expect ("two", "here");
	current = "relative directory";
	set_option (find_dialog (MAIN), "in directory", TRUE);
	gtk_entry_set_text (GTK_ENTRY (get_widget (find_dialog (MAIN), GTK_TYPE_ENTRY, 0)), "below");
	expect ("one", "below/here");
	g_free (path);
}

/* Links to directories above don't lead to an endless search */
static void check_circles (void)
{
	run ("mkdir -p circles/a/b; cd circles/a; touch b/x; ln -s .. up; ln -s .. b/up; ln -s . here");
	current = "circular links";
	prepare ("circles");
	set_text ("name", 0, "x");
	expect ("circles", "a/b/x");
}

static gboolean opened (const gchar *name)
{
	gchar *path = root (name);
	gboolean found = g_file_test (path, G_FILE_TEST_EXISTS);
	g_free (path);
	return found;
}

/* A search which lasts until it's stopped: grep waits for more of a file */
static void check_course (void)
{
	guint i;
	run ("mkdir course; cd course; for i in $(seq 300); do echo x > $i; done; "
		"mkdir ../bin; printf '#!/bin/sh\\n: > \"$E2_FIND_TEST/started\"\\nexec sleep 300\\n' > ../bin/grep; "
		"chmod 755 ../bin/grep");
	gchar *path = g_strconcat (g_getenv ("E2_FIND_TEST"), "/bin:", g_getenv ("PATH"), NULL);
	gchar *before = g_strdup (g_getenv ("PATH"));
	for (i = 0; i < 6; i++)
	{
		static const gchar *names[] = {"stopping", "closing", "closing the window", "stopping at once",
			"closing at once", "closing and opening again"};
		current = names[i];
		prepare ("course");
		set_text ("content", 0, "x");
		run ("rm -f started");
		g_setenv ("PATH", path, TRUE);
		start ();
		if (i < 3 || i == 5)
			WAIT_FOR (opened ("started"));
		CHECK (!gtk_widget_get_sensitive (get_button ("Find")));
		if (i == 0 || i == 3)
		{
			CHECK (gtk_widget_get_sensitive (get_button ("Stop")));
			gtk_button_clicked (GTK_BUTTON (get_button ("Stop")));
			WAIT_FOR (is_idle ());
			CHECK (!gtk_widget_get_sensitive (get_button ("Stop")));
		}
		else
		{
			if (i == 2)
				close_window (find_dialog (MAIN));
			else
				close_dialog ();
			WAIT_FOR (find_dialog (MAIN) == NULL);
			if (i == 5)
				open_dialog ();
		}
		check_lock ();
		g_setenv ("PATH", before, TRUE);
	}
	current = "after stopping";
	prepare ("course");
	set_text ("content", 0, "x");
	set_text ("name", 0, "30?");
	expect ("course", "300");

	/* stopping while the results are being shown */
	for (i = 0; i < 30; i++)
	{
		current = "stopping a fast search";
		prepare ("course");
		set_text ("name", 0, "*");
		start ();
		guint wait = i;
		while (wait-- > 0)
			pump ();
		gtk_button_clicked (GTK_BUTTON (get_button ("Stop")));
		WAIT_FOR (is_idle ());
		check_lock ();
	}
	g_free (path);
	g_free (before);
}

/* The choices are kept for the next dialog */
static void check_remembered (void)
{
	current = "remembered choices";
	prepare ("one");
	set_options ("name/is like|type/fifo|size/more than");
	set_text ("name", 0, "abc");
	set_text ("size", 0, "12");
	close_dialog ();
	open_dialog ();
	CHECK (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (find_widget (get_page ("name"), "is like", GTK_TYPE_TOGGLE_BUTTON))));
	CHECK (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (find_widget (get_page ("type"), "fifo", GTK_TYPE_TOGGLE_BUTTON))));
	CHECK (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (find_widget (get_page ("size"), "more than", GTK_TYPE_TOGGLE_BUTTON))));
	CHECK (!strcmp (gtk_entry_get_text (GTK_ENTRY (get_widget (get_page ("name"), GTK_TYPE_ENTRY, 0))), "abc"));
	CHECK (!strcmp (gtk_entry_get_text (GTK_ENTRY (get_widget (get_page ("size"), GTK_TYPE_ENTRY, 0))), "12"));
	/* only one dialog at a time */
	OPENBGL
	e2_action_run_simple_from ("command.detfind", NULL, app.main_window);
	CLOSEBGL
	close_dialog ();
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"names", check_names},
	{"contents", check_contents},
	{"types", check_types},
	{"times", check_times},
	{"sizes", check_sizes},
	{"permissions", check_permissions},
	{"owners", check_owners},
	{"mimetypes", check_mimetypes},
	{"protected", check_protected},
	{"invalid", check_invalid},
	{"places", check_places},
	{"circles", check_circles},
	{"remembered", check_remembered},
	{"course", check_course},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| busy (&app.pane1.view) || busy (&app.pane2.view))
		return TRUE;
	guint i;
	const gchar *only = g_getenv ("E2_FIND_CHECK");
	CLOSEBGL
	configure ();
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
		if (only == NULL || !strcmp (checks[i].name, only))
		{
			checks[i].run ();
			close_dialog ();
			if (wrong)
				g_error ("wrong results");
			g_print ("%s: checked\n", checks[i].name);
		}
	OPENBGL
	g_print ("find checks passed\n");
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__((constructor)) static void schedule (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (500, tick, NULL);
}
