/* The internal editor: nothing is lost or changed unintentionally when files are saved. */
#include "emelfm2.h"
#include "e2_action.h"
#include "e2_cl_option.h"
#include "e2_dialog.h"
#include "e2_option.h"
#include "e2_view_dialog.h"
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
	g_usleep (5000);
	CLOSEBGL
}

static void set_deadline (void)
{
	deadline = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;
}

/* Stop with the text of the output pane */
static void fail (gint line, const gchar *condition)
{
	GtkTextIter start, end;
	gtk_text_buffer_get_bounds (app.tab.buffer, &start, &end);
	g_error ("line %d: %s, output:\n%s", line, condition,
		gtk_text_buffer_get_text (app.tab.buffer, &start, &end, FALSE));
}

#define CHECK(condition) do { if (!(condition)) fail (__LINE__, #condition); } while (0)
#define WAIT_FOR(condition) do { set_deadline (); while (!(condition)) \
	{ if (g_get_monotonic_time () > deadline) fail (__LINE__, #condition); pump (); } } while (0)

static GtkWidget *find_child (GtkWidget *widget, GType type, const gchar *text)
{
	GtkWidget *found = NULL;
	if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type)
		&& (text == NULL || !strcmp (gtk_label_get_text (GTK_LABEL (widget)), text)))
		return widget;
	if (GTK_IS_CONTAINER (widget))
	{
		GList *children = gtk_container_get_children (GTK_CONTAINER (widget)), *child;
		for (child = children; child != NULL && found == NULL; child = child->next)
			found = find_child (child->data, type, text);
		g_list_free (children);
	}
	return found;
}

/* In any of the shown dialogs */
static GtkWidget *find_shown (GType type, const gchar *text)
{
	GList *windows = gtk_window_list_toplevels (), *item;
	GtkWidget *found = NULL;
	for (item = windows; item != NULL && found == NULL; item = item->next)
		if (GTK_IS_DIALOG (item->data) && gtk_widget_get_visible (item->data))
			found = find_child (item->data, type, text);
	g_list_free (windows);
	return found;
}

static gboolean has_output (const gchar *text)
{
	GtkTextIter start;
	gtk_text_buffer_get_start_iter (app.tab.buffer, &start);
	return gtk_text_iter_forward_search (&start, text, 0, NULL, NULL, NULL);
}

static GtkTextView *editor;
#define DIALOG GTK_DIALOG (gtk_widget_get_toplevel (GTK_WIDGET (editor)))
#define BUFFER gtk_text_view_get_buffer (editor)

static gboolean open_file (const gchar *path)
{
	CHECK (find_shown (GTK_TYPE_TEXT_VIEW, NULL) == NULL);
	if (!e2_edit_dialog_create (path, NULL))
		return FALSE;
	editor = GTK_TEXT_VIEW (find_shown (GTK_TYPE_TEXT_VIEW, NULL));
	CHECK (editor != NULL);
	pump ();
	return TRUE;
}

static void close_editor (void)
{
	gtk_dialog_response (DIALOG, GTK_RESPONSE_CLOSE);
	WAIT_FOR (find_shown (GTK_TYPE_TEXT_VIEW, NULL) == NULL);
}

static void save (void)
{
	gtk_dialog_response (DIALOG, E2_RESPONSE_USER2);
}

/* Like the user does it */
static void type_text (const gchar *text)
{
	gtk_text_buffer_insert_interactive_at_cursor (BUFFER, text, -1, TRUE);
}

static void press_key_at (GtkWidget *widget, guint keyval, GdkModifierType state)
{
	GdkEvent *event = gdk_event_new (GDK_KEY_PRESS);
	event->key.window = g_object_ref (gtk_widget_get_window (widget));
	event->key.keyval = keyval;
	event->key.state = state;
	event->key.string = g_strdup ("");
	/* the key bindings of GTK use this */
	GdkKeymapKey *keys;
	gint count;
	if (gdk_keymap_get_entries_for_keyval (gdk_keymap_get_for_display (
			gdk_display_get_default ()), keyval, &keys, &count))
	{
		event->key.hardware_keycode = keys[0].keycode;
		event->key.group = keys[0].group;
		g_free (keys);
	}
#ifdef USE_GTK3_0
	gdk_event_set_device (event, gdk_seat_get_keyboard (
		gdk_display_get_default_seat (gdk_display_get_default ())));
#endif
	gtk_widget_event (widget, event);
	gdk_event_free (event);
}

static void press_key (guint keyval, GdkModifierType state)
{
	press_key_at (GTK_WIDGET (editor), keyval, state);
}

static gchar *get_text (void)
{
	GtkTextIter start, end;
	gtk_text_buffer_get_bounds (BUFFER, &start, &end);
	return gtk_text_buffer_get_text (BUFFER, &start, &end, FALSE);
}

static gchar *file (const gchar *name)
{
	return g_build_filename (g_getenv ("E2_EDITOR_TEST"), "one", name, NULL);
}

static void write_file (const gchar *name, const gchar *data, gssize length)
{
	gchar *path = file (name);
	CHECK (g_file_set_contents (path, data, length, NULL));
	g_free (path);
}

static void check_file (gint line, const gchar *name, const gchar *data, gssize length)
{
	gchar *path = file (name), *content;
	gsize size;
	if (!g_file_get_contents (path, &content, &size, NULL))
		fail (line, name);
	if (length < 0)
		length = strlen (data);
	if (size != (gsize) length || memcmp (content, data, size))
	{
		gchar *found = g_strescape (content, NULL), *expected = g_strescape (data, NULL);
		g_printerr ("%s has %u bytes instead of %u: \"%s\", expected \"%s\"\n",
			name, (guint) size, (guint) length, found, expected);
		fail (line, "content of a file");
	}
	g_free (content);
	g_free (path);
}
#define CHECK_FILE(name,data,length) check_file (__LINE__, name, data, length)

static void check_text (gint line, const gchar *expected, gboolean modified)
{
	gchar *text = get_text ();
	if (strcmp (text, expected) || gtk_text_buffer_get_modified (BUFFER) != modified)
	{
		g_printerr ("\"%s\", modified: %d, instead of \"%s\", modified: %d\n",
			g_strescape (text, NULL), !modified, g_strescape (expected, NULL), modified);
		fail (line, "edited text");
	}
	g_free (text);
}
#define CHECK_TEXT(text,modified) check_text (__LINE__, text, modified)

static guint file_mode (const gchar *name)
{
	struct stat info;
	gchar *path = file (name);
	CHECK (lstat (path, &info) == 0);
	g_free (path);
	return info.st_mode;
}

/* Saved files keep their permissions, links stay links, with and without a backup */
static void check_saving (void)
{
	guint i;
	for (i = 0; i < 2; i++)
	{
		gchar *path = file ("data"), *link = file ("link"), *backup = file ("link~");
		gchar *new_text = g_strdup_printf ("%u. new old\n", i);
		e2_option_bool_set ("edit-save-backup", i);
		write_file ("data", "old\n", -1);
		CHECK (g_chmod (path, 0640) == 0);
		CHECK (i == 1 || symlink ("data", link) == 0);
		CHECK (open_file (link));
		gtk_text_buffer_set_text (BUFFER, new_text, -1);
		save ();
		CHECK (!gtk_text_buffer_get_modified (BUFFER));
		close_editor ();
		CHECK_FILE ("data", new_text, -1);
		CHECK (S_ISLNK (file_mode ("link")));
		CHECK (file_mode ("data") == (S_IFREG | 0640));
		CHECK (g_file_test (backup, G_FILE_TEST_EXISTS) == (i == 1));
		if (i == 1)
		{
			CHECK_FILE ("link~", "old\n", -1);
			CHECK (file_mode ("link~") == (S_IFREG | 0640));
			/* an older backup is replaced */
			CHECK (open_file (path));
			gtk_text_buffer_set_text (BUFFER, "newer\n", -1);
			save ();
			gtk_text_buffer_set_text (BUFFER, "newest\n", -1);
			save ();
			close_editor ();
			CHECK_FILE ("data", "newest\n", -1);
			CHECK_FILE ("data~", "newer\n", -1);
		}
		g_free (new_text);
		g_free (path);
		g_free (link);
		g_free (backup);
	}
	/* no leftovers */
	gchar *directory = file ("");
	GDir *dir = g_dir_open (directory, 0, NULL);
	const gchar *name;
	while ((name = g_dir_read_name (dir)) != NULL)
		CHECK (strstr (name, "tmp") == NULL);
	g_dir_close (dir);
	g_free (directory);
}

/* A writable file in a directory which isn't writable */
static void check_unwritable_directory (void)
{
	const gchar *texts[] = {"longer than before\n", "shorter\n", ""};
	guint i;
	gchar *directory = file ("fixed"), *path = file ("fixed/data");
	CHECK (g_mkdir (directory, 0755) == 0);
	write_file ("fixed/data", "before\n", -1);
	CHECK (g_chmod (path, 0600) == 0 && g_chmod (directory, 0555) == 0);
	for (i = 0; i < G_N_ELEMENTS (texts); i++)
	{
		CHECK (open_file (path));
		gtk_text_buffer_set_text (BUFFER, texts[i], -1);
		save ();
		CHECK (!gtk_text_buffer_get_modified (BUFFER));
		close_editor ();
		CHECK_FILE ("fixed/data", texts[i], -1);
		CHECK (file_mode ("fixed/data") == (S_IFREG | 0600));
	}
	CHECK (g_chmod (directory, 0755) == 0);
	g_free (directory);
	g_free (path);
}

/* Only the changed line differs */
static void check_line_ends (void)
{
	const struct { const gchar *before, *shown, *after; } cases[] =
	{
		{"a\nb\n", "a\nb\n", "+a\nb\n"},
		{"a\r\nb\r\n", "a\nb\n", "+a\r\nb\r\n"},
		{"a\r\n\r\n\r\nlast", "a\n\n\nlast", "+a\r\n\r\n\r\nlast"},
		{"\r\n", "\n", "+\r\n"},
		{"a\rb\r", "a\nb\n", "+a\rb\r"},
		/* nothing is converted if there are different ones */
		{"a\r\nb\nc\r\n", NULL, "+a\r\nb\nc\r\n"},
		{"a\nb\r\nc\n", NULL, "+a\nb\r\nc\n"},
		{"a\rb\r\nc\n", NULL, "+a\rb\r\nc\n"},
		{"a\r\nb\rc\r\n", NULL, "+a\r\nb\rc\r\n"},
	};
	guint i;
	gchar *path = file ("lines"), *text;
	for (i = 0; i < G_N_ELEMENTS (cases); i++)
	{
		write_file ("lines", cases[i].before, -1);
		CHECK (open_file (path));
		text = get_text ();
		CHECK (cases[i].shown == NULL || !strcmp (text, cases[i].shown));
		g_free (text);
		type_text ("+");
		save ();
		/* the text isn't affected */
		text = get_text ();
		CHECK (cases[i].shown == NULL || !strcmp (text + 1, cases[i].shown));
		g_free (text);
		close_editor ();
		CHECK_FILE ("lines", cases[i].after, -1);
	}
	/* many lines */
	GString *before = g_string_new (""), *after = g_string_new ("+");
	for (i = 0; i < 2000; i++)
	{
		g_string_append_printf (before, "%u%s\r\n", i, (i % 3) ? "" : "\303\244");
		g_string_append_printf (after, "%u%s\r\n", i, (i % 3) ? "" : "\303\244");
	}
	write_file ("lines", before->str, -1);
	CHECK (open_file (path));
	type_text ("+");
	save ();
	close_editor ();
	CHECK_FILE ("lines", after->str, -1);
	g_string_free (before, TRUE);
	g_string_free (after, TRUE);
	g_free (path);
}

/* Files are saved in their encoding, completely */
static void check_encodings (void)
{
#define DATA(string) string, sizeof (string) - 1
	const struct { const gchar *before; gssize length; const gchar *shown, *typed, *after; gssize new_length; } cases[] =
	{
		{DATA (""), "", "+", DATA ("+")},
		{DATA ("\303\244\n"), "\303\244\n", "+", DATA ("+\303\244\n")},
		{DATA ("\344\n"), "\303\244\n", "+", DATA ("+\344\n")},
		{DATA ("\377\376\344\0b\0\r\0\n\0c\0"), "\303\244b\nc", "+\n", DATA ("\377\376+\0\r\0\n\0\344\0b\0\r\0\n\0c\0")},
		{DATA ("\376\377\0\344\0b\0\n"), "\303\244b\n", "+", DATA ("\376\377\0+\0\344\0b\0\n")},
		{DATA ("\377\376\0\0b\0\0\0\n\0\0\0"), "b\n", "+", DATA ("\377\376\0\0+\0\0\0b\0\0\0\n\0\0\0")},
		{DATA ("\377\376"), "", "+", DATA ("\377\376+\0")},
		{DATA ("\357\273\277b\n"), "b\n", "+", DATA ("\357\273\277+b\n")},
		{DATA ("\357\273\277"), "", "+", DATA ("\357\273\277+")},
		/* not possible with the former encoding */
		{DATA ("\344\n"), "\303\244\n", "\346\227\245", DATA ("\346\227\245\303\244\n")},
		/* something like the start of other encodings */
		{DATA ("a~"), "a~", "+", DATA ("+a~")},
		{DATA ("a~{"), "a~{", "+", DATA ("+a~{")},
		{DATA ("a\033"), "a\033", "+", DATA ("+a\033")},
		{DATA ("a\033$"), "a\033$", "+", DATA ("+a\033$")},
	};
	guint i;
	gchar *path = file ("text"), *text;
	for (i = 0; i < G_N_ELEMENTS (cases); i++)
	{
		write_file ("text", cases[i].before, cases[i].length);
		CHECK (open_file (path));
		text = get_text ();
		if (strcmp (text, cases[i].shown))
			g_printerr ("%u: \"%s\"\n", i, g_strescape (text, NULL));
		CHECK (!strcmp (text, cases[i].shown));
		g_free (text);
		type_text (cases[i].typed);
		save ();
		CHECK (!gtk_text_buffer_get_modified (BUFFER));
		close_editor ();
		CHECK_FILE ("text", cases[i].after, cases[i].new_length);
	}
	CHECK (has_output ("Reverting to UTF-8"));
	g_free (path);
}

/* Other data would be lost, so there's no editor for them */
static void check_binary (void)
{
	const struct { const gchar *data; gssize length; } cases[] =
	{
		{DATA ("a\0b")}, {DATA ("text\0")}, {DATA ("\0")}, {DATA ("\0text")}, {DATA ("\344\0")}, {DATA ("\357\273\277a\0")},
		{DATA ("\377\376a\0\0\0")}, {DATA ("\377\376a")},
	};
	guint i;
	gchar *path = file ("binary");
	for (i = 0; i < G_N_ELEMENTS (cases); i++)
	{
		write_file ("binary", cases[i].data, cases[i].length);
		if (i < G_N_ELEMENTS (cases) - 1)
			CHECK (!open_file (path));
		else
		{
			/* wrong, but can be shown completely */
			CHECK (open_file (path));
			close_editor ();
		}
		CHECK (find_shown (GTK_TYPE_TEXT_VIEW, NULL) == NULL);
		CHECK_FILE ("binary", cases[i].data, cases[i].length);
	}
	CHECK (has_output ("binary data"));
	g_free (path);
}

/* The cursor doesn't blink any more after closing */
static void check_timers (void)
{
	guint i, j;
	gchar *path = file ("timers");
	write_file ("timers", "text", -1);
	for (i = 0; i < 5; i++)
	{
		CHECK (open_file (path));
		for (j = 0; j < i; j++)
			press_key (GDK_Right, 0);
		close_editor ();
		for (j = 0; j < 10; j++)
			pump ();
	}
	g_free (path);
}

/* What is undone together, and whether the text is the saved one */
static void check_undo (void)
{
	guint i;
	GtkTextIter start, end;
	gchar *path = file ("undo");
	#define UNDO press_key (GDK_z, GDK_CONTROL_MASK)
	#define REDO press_key (GDK_z, GDK_CONTROL_MASK | GDK_SHIFT_MASK)
	write_file ("undo", "text", -1);
	CHECK (open_file (path));
	press_key (GDK_a, 0);
	press_key (GDK_b, 0);
	CHECK_TEXT ("abtext", TRUE);
	UNDO;
	CHECK_TEXT ("text", FALSE);
	UNDO;
	CHECK_TEXT ("text", FALSE);
	REDO;
	CHECK_TEXT ("abtext", TRUE);
	save ();
	CHECK_TEXT ("abtext", FALSE);
	/* the state before saving isn't the saved one */
	UNDO;
	CHECK_TEXT ("text", TRUE);
	REDO;
	CHECK_TEXT ("abtext", FALSE);
	/* a different change instead of the saved one */
	UNDO;
	press_key (GDK_c, 0);
	CHECK_TEXT ("ctext", TRUE);
	type_text ("+");
	CHECK_TEXT ("c+text", TRUE);
	UNDO;
	CHECK_TEXT ("ctext", TRUE);
	UNDO;
	CHECK_TEXT ("text", TRUE);
	save ();
	CHECK_TEXT ("text", FALSE);
	CHECK_FILE ("undo", "text", -1);
	/* typed in the middle of what was saved */
	press_key (GDK_a, 0);
	save ();
	press_key (GDK_b, 0);
	CHECK_TEXT ("abtext", TRUE);
	UNDO;
	CHECK_TEXT ("atext", FALSE);
	UNDO;
	CHECK_TEXT ("text", TRUE);
	save ();
	/* several changes in one step, like an insertion which replaces the selection */
	for (i = 0; i < 3; i++)
	{
		gtk_text_buffer_get_bounds (BUFFER, &start, &end);
		gtk_text_buffer_select_range (BUFFER, &start, &end);
		if (i == 0)
			press_key (GDK_x, 0);
		else
		{
			gtk_text_buffer_begin_user_action (BUFFER);
			gtk_text_buffer_delete_selection (BUFFER, TRUE, TRUE);
			type_text ("x");
			if (i == 2)
				type_text ("y");
			gtk_text_buffer_end_user_action (BUFFER);
		}
		CHECK_TEXT ((i == 2) ? "xy" : "x", TRUE);
		UNDO;
		CHECK_TEXT ("text", FALSE);
		REDO;
		CHECK_TEXT ((i == 2) ? "xy" : "x", TRUE);
		UNDO;
		CHECK_TEXT ("text", FALSE);
	}
	/* a step doesn't include the one before */
	press_key (GDK_a, 0);
	type_text ("b");
	type_text ("c");
	UNDO;
	CHECK_TEXT ("abtext", TRUE);
	UNDO;
	CHECK_TEXT ("atext", TRUE);
	UNDO;
	CHECK_TEXT ("text", FALSE);
	/* insertion of a part of a string */
	gtk_text_buffer_get_start_iter (BUFFER, &start);
	gtk_text_buffer_insert_interactive (BUFFER, &start, "abcdef", 3, TRUE);
	CHECK_TEXT ("abctext", TRUE);
	UNDO;
	CHECK_TEXT ("text", FALSE);
	close_editor ();
	CHECK_FILE ("undo", "text", -1);
	g_free (path);
}

static void collect_entries (GtkWidget *widget, gpointer entries)
{
	if (GTK_IS_ENTRY (widget))
		g_ptr_array_add (entries, widget);
	else if (GTK_IS_CONTAINER (widget))
		gtk_container_foreach (GTK_CONTAINER (widget), collect_entries, entries);
}

static GtkDialog *find_viewer (void)
{
	GtkDialog *viewer = NULL;
	GList *windows = gtk_window_list_toplevels (), *item;
	for (item = windows; item != NULL; item = item->next)
		if (item->data != DIALOG && GTK_IS_DIALOG (item->data) && gtk_widget_get_visible (item->data))
			viewer = item->data;
	g_list_free (windows);
	CHECK (viewer != NULL);
	return viewer;
}

/* A viewer doesn't change the keys of an open editor */
static void check_keys (void)
{
	gchar *path = file ("keys");
	write_file ("keys", "text text", -1);
	CHECK (open_file (path));
	GtkWidget *panel = gtk_widget_get_ancestor (find_child (GTK_WIDGET (DIALOG), GTK_TYPE_ENTRY, NULL), GTK_TYPE_BOX);
	CHECK (!gtk_widget_get_mapped (panel));
	e2_view_dialog_create (path);
	press_key (GDK_r, GDK_CONTROL_MASK);
	pump ();
	CHECK (gtk_widget_get_mapped (panel));
	gtk_dialog_response (find_viewer (), GTK_RESPONSE_CLOSE);
	/* Return in the replacement entry replaces, too */
	GPtrArray *entries = g_ptr_array_new ();
	collect_entries (GTK_WIDGET (DIALOG), entries);
	CHECK (entries->len == 2);
	gtk_entry_set_text (entries->pdata[0], "text");
	gtk_entry_set_text (entries->pdata[1], "new");
	gtk_dialog_response (DIALOG, E2_RESPONSE_FIND);
	CHECK (gtk_text_buffer_get_has_selection (BUFFER));
	/* that selects the text in the entry, so the match isn't selected any more */
	gtk_widget_grab_focus (entries->pdata[1]);
	CHECK (!gtk_text_buffer_get_has_selection (BUFFER));
	press_key_at (entries->pdata[1], GDK_Return, 0);
	CHECK_TEXT ("new text", TRUE);
	/* nothing is replaced if the cursor was moved */
	gtk_dialog_response (DIALOG, E2_RESPONSE_FIND);
	CHECK (gtk_text_buffer_get_has_selection (BUFFER));
	GtkTextIter iter;
	gtk_text_buffer_get_start_iter (BUFFER, &iter);
	gtk_text_buffer_place_cursor (BUFFER, &iter);
	press_key_at (entries->pdata[1], GDK_Return, 0);
	CHECK_TEXT ("new text", TRUE);
	save ();
	g_ptr_array_free (entries, TRUE);
	close_editor ();
	g_free (path);
}

static void search (GtkDialog *dialog, const gchar *text)
{
	GPtrArray *entries = g_ptr_array_new ();
	collect_entries (GTK_WIDGET (dialog), entries);
	gtk_entry_set_text (entries->pdata[0], text);
	g_ptr_array_free (entries, TRUE);
	gtk_dialog_response (dialog, E2_RESPONSE_FIND);
}

static gboolean is_highlighted (gint offset)
{
	GtkTextIter iter;
	GtkTextTag *tag = gtk_text_tag_table_lookup (gtk_text_buffer_get_tag_table (BUFFER), "matched");
	gtk_text_buffer_get_iter_at_offset (BUFFER, &iter, offset);
	return gtk_text_iter_has_tag (&iter, tag);
}

/* Matches are highlighted independently in each window */
static void check_highlighting (void)
{
	gchar *path = file ("highlighted");
	write_file ("highlighted", "one two", -1);
	CHECK (open_file (path));
	e2_view_dialog_create (path);
	/* the first response only shows the entries */
	gtk_dialog_response (DIALOG, E2_RESPONSE_FIND);
	gtk_dialog_response (find_viewer (), E2_RESPONSE_FIND);
	search (DIALOG, "one");
	CHECK (is_highlighted (0) && !is_highlighted (4));
	search (find_viewer (), "two");
	CHECK (is_highlighted (0) && !is_highlighted (4));
	search (DIALOG, "two");
	CHECK (!is_highlighted (0) && is_highlighted (4));
	gtk_dialog_response (find_viewer (), GTK_RESPONSE_CLOSE);
	close_editor ();
	g_free (path);
}

static GtkWidget *toggle (const gchar *label)
{
	GtkWidget *found = find_shown (GTK_TYPE_LABEL, label);
	CHECK (found != NULL);
	return gtk_widget_get_ancestor (found, GTK_TYPE_TOGGLE_BUTTON);
}

static void set_option (const gchar *label, gboolean state)
{
	gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (toggle (label)), state);
}

/* Answer the questions about single replacements */
static const gchar *answers;
static gboolean answer (gpointer data)
{
	CLOSEBGL
	GtkWidget *label = find_shown (GTK_TYPE_LABEL, "Replace this one ?");
	if (label != NULL && *answers != '\0')
	{
		GtkWidget *question = gtk_widget_get_toplevel (label);
		CHECK (gtk_window_get_modal (GTK_WINDOW (question)));
		gchar key = *answers++;
		gtk_dialog_response (GTK_DIALOG (question), (key == 'y') ? GTK_RESPONSE_YES
			: (key == 'n') ? GTK_RESPONSE_NO : GTK_RESPONSE_DELETE_EVENT);
		/* don't answer twice, this is called again before the wait is over */
		gtk_widget_hide (question);
	}
	OPENBGL
	return TRUE;
}

/* All occurrences are replaced once */
static void check_replacing (void)
{
	enum { CASE = 1, WORDS = 2, BACK = 4, WRAP = 8 };
	const struct { const gchar *text; gint cursor; const gchar *find, *replace; guint options; const gchar *answers, *result; } cases[] =
	{
		{"a b a b a", 0, "a", "x", 0, NULL, "x b x b x"},
		{"a b a b a", 0, "a", "aa", WRAP, NULL, "aa b aa b aa"},
		{"a b a b a", 2, "a", "ba", WRAP, NULL, "ba b ba b ba"},
		{"a b a b a", 2, "a", "ab", 0, NULL, "a b ab b ab"},
		{"a b a b a", 0, "a", "", WRAP, NULL, " b  b "},
		{"a b a b a", 9, "a", "ba", BACK, NULL, "ba b ba b ba"},
		{"a b a b a", 9, "a", "ba", BACK | WRAP, NULL, "ba b ba b ba"},
		{"a b a b a", 6, "a", "ba", BACK, NULL, "ba b ba b a"},
		{"a b a b a", 6, "a", "ab", BACK | WRAP, NULL, "ab b ab b ab"},
		{"aaaa", 1, "aa", "a", WRAP, NULL, "aaa"},
		{"aaaa", 3, "aa", "a", WRAP | BACK, NULL, "aaa"},
		{"A a", 0, "a", "x", 0, NULL, "x x"},
		{"A a", 0, "a", "x", CASE, NULL, "A x"},
		{"foo foobar barfoo foo", 0, "foo", "x", WORDS, NULL, "x foobar barfoo x"},
		{"foo foobar barfoo foo", 0, "foo", "x", WORDS | CASE, NULL, "x foobar barfoo x"},
		{"foo foobar barfoo foo", 21, "foo", "x", WORDS | BACK, NULL, "x foobar barfoo x"},
		{"\303\244 a\303\244\n\303\244", 0, "\303\244", "\346\227\245", 0, NULL, "\346\227\245 a\346\227\245\n\346\227\245"},
		{"a a a a", 0, "a", "aa", WRAP, "yyyy", "aa aa aa aa"},
		{"a a a a", 0, "a", "x", WRAP, "nyny", "a x a x"},
		{"a a a a", 0, "a", "x", WRAP, "yc", "x a a a"},
		{"a a a a", 7, "a", "x", BACK, "ynyn", "a x a x"},
	};
	guint i;
	gchar *path = file ("replace");
	guint timer = g_timeout_add (100, answer, NULL);
	for (i = 0; i < G_N_ELEMENTS (cases); i++)
	{
		GtkTextIter iter;
		answers = (cases[i].answers != NULL) ? cases[i].answers : "";
		write_file ("replace", cases[i].text, -1);
		CHECK (open_file (path));
		gtk_text_buffer_get_iter_at_offset (BUFFER, &iter, cases[i].cursor);
		gtk_text_buffer_place_cursor (BUFFER, &iter);
		gtk_dialog_response (DIALOG, E2_RESPONSE_USER1);
		set_option ("all", TRUE);
		set_option ("confirm", cases[i].answers != NULL);
		set_option ("match case", (cases[i].options & CASE) != 0);
		set_option ("whole words", (cases[i].options & WORDS) != 0);
		set_option ("backward", (cases[i].options & BACK) != 0);
		set_option ("loop", (cases[i].options & WRAP) != 0);
		GPtrArray *entries = g_ptr_array_new ();
		collect_entries (GTK_WIDGET (DIALOG), entries);
		CHECK (entries->len == 2);
		gtk_entry_set_text (entries->pdata[0], cases[i].find);
		gtk_entry_set_text (entries->pdata[1], cases[i].replace);
		g_ptr_array_free (entries, TRUE);
		gtk_dialog_response (DIALOG, E2_RESPONSE_FIND);
		CHECK (gtk_text_buffer_get_has_selection (BUFFER));
		gtk_dialog_response (DIALOG, E2_RESPONSE_USER1);
		CHECK (*answers == '\0');
		gchar *text = get_text ();
		if (strcmp (text, cases[i].result))
		{
			g_printerr ("case %u: \"%s\" instead of \"%s\"\n", i, text, cases[i].result);
			CHECK (!"replaced correctly");
		}
		g_free (text);
		if (cases[i].answers == NULL)
		{
			UNDO;
			CHECK_TEXT (cases[i].text, FALSE);
			REDO;
		}
		save ();
		close_editor ();
	}
	g_source_remove (timer);
	g_free (path);
}

/* Activate an item of the context menu */
static void use_menu (const gchar *label)
{
	gboolean handled;
	GList *windows, *item;
	GtkWidget *found = NULL;
	g_signal_emit_by_name (editor, "popup-menu", &handled);
	pump ();
	windows = gtk_window_list_toplevels ();
	for (item = windows; item != NULL && found == NULL; item = item->next)
		if (!GTK_IS_DIALOG (item->data) && item->data != app.main_window
			&& gtk_widget_get_visible (item->data))
			found = find_child (item->data, GTK_TYPE_LABEL, label);
	g_list_free (windows);
	CHECK (found != NULL);
	found = gtk_widget_get_ancestor (found, GTK_TYPE_MENU_ITEM);
	CHECK (gtk_widget_get_sensitive (found));
	GtkWidget *menu = gtk_widget_get_parent (found);
	gtk_menu_item_activate (GTK_MENU_ITEM (found));
	gtk_menu_popdown (GTK_MENU (menu));
	pump ();
}

static gboolean confirm_revert (gpointer data)
{
	CLOSEBGL
	GtkWidget *label = find_shown (GTK_TYPE_LABEL, "Reverting to saved version cannot be undone");
	if (label != NULL)
		gtk_dialog_response (GTK_DIALOG (gtk_widget_get_toplevel (label)), GTK_RESPONSE_YES);
	OPENBGL
	return label == NULL;
}

/* The editor works as before with the saved text */
static void check_reverting (void)
{
	guint i;
	gchar *path = file ("revert");
	write_file ("revert", "a b a", -1);
	CHECK (open_file (path));
	for (i = 0; i < 2; i++)
	{
		press_key (GDK_x, 0);
		CHECK_TEXT ("xa b a", TRUE);
		g_timeout_add (100, confirm_revert, NULL);
		use_menu ("Revert");
		CHECK_TEXT ("a b a", FALSE);
		/* there's nothing to undo or redo */
		UNDO;
		REDO;
		CHECK_TEXT ("a b a", FALSE);
		type_text ("+");
		CHECK_TEXT ("+a b a", TRUE);
		UNDO;
		CHECK_TEXT ("a b a", FALSE);
	}
	/* what isn't readable any more is kept */
	type_text ("+");
	CHECK (g_unlink (path) == 0);
	g_timeout_add (100, confirm_revert, NULL);
	use_menu ("Revert");
	CHECK_TEXT ("+a b a", TRUE);
	UNDO;
	CHECK_TEXT ("a b a", FALSE);
	/* searching uses a tag of the text, former search options are kept */
	gtk_dialog_response (DIALOG, E2_RESPONSE_FIND);
	set_option ("backward", FALSE);
	set_option ("whole words", FALSE);
	GPtrArray *entries = g_ptr_array_new ();
	collect_entries (GTK_WIDGET (DIALOG), entries);
	gtk_entry_set_text (entries->pdata[0], "a");
	g_ptr_array_free (entries, TRUE);
	gtk_dialog_response (DIALOG, E2_RESPONSE_FIND);
	CHECK (gtk_text_buffer_get_has_selection (BUFFER));
	close_editor ();
	g_free (path);
}

static gboolean choose_file (gpointer path)
{
	GList *windows, *item;
	gboolean done = FALSE;
	CLOSEBGL
	windows = gtk_window_list_toplevels ();
	for (item = windows; item != NULL; item = item->next)
		if (GTK_IS_FILE_CHOOSER (item->data) && gtk_widget_get_visible (item->data))
		{
			gchar *chosen = gtk_file_chooser_get_filename (item->data);
			done = !g_strcmp0 (chosen, path);
			if (done)
				gtk_dialog_response (item->data, GTK_RESPONSE_OK);
			else
			{
				gchar *folder = g_path_get_dirname (path), *name = g_path_get_basename (path);
				gtk_file_chooser_set_current_folder (item->data, folder);
				gtk_file_chooser_set_current_name (item->data, name);
				g_free (folder);
				g_free (name);
			}
			g_free (chosen);
			break;
		}
	g_list_free (windows);
	OPENBGL
	return !done;
}

/* Another file, with the usual permissions */
static void check_saving_as (void)
{
	GtkTextIter start, end;
	gchar *path = file ("first"), *other = file ("second"), *part = file ("third");
	write_file ("first", "one two three", -1);
	CHECK (g_chmod (path, 0600) == 0);
	CHECK (open_file (path));
	gtk_text_buffer_get_iter_at_offset (BUFFER, &start, 4);
	gtk_text_buffer_get_iter_at_offset (BUFFER, &end, 7);
	gtk_text_buffer_select_range (BUFFER, &start, &end);
	g_timeout_add (100, choose_file, part);
	use_menu ("Save selection..");
	CHECK_FILE ("third", "two", -1);
	CHECK (file_mode ("third") == (S_IFREG | 0640));
	CHECK (gtk_text_buffer_get_selection_bounds (BUFFER, &start, &end));
	CHECK (gtk_text_iter_get_offset (&start) == 4 && gtk_text_iter_get_offset (&end) == 7);
	gtk_text_buffer_place_cursor (BUFFER, &start);
	type_text ("+");
	g_timeout_add (100, choose_file, other);
	use_menu ("Save as..");
	CHECK_FILE ("first", "one two three", -1);
	CHECK_FILE ("second", "one +two three", -1);
	CHECK (file_mode ("second") == (S_IFREG | 0640));
	CHECK (!gtk_text_buffer_get_modified (BUFFER));
	/* that's the edited file now */
	CHECK (find_child (GTK_WIDGET (DIALOG), GTK_TYPE_LABEL, other) != NULL);
	type_text ("+");
	save ();
	CHECK_FILE ("first", "one two three", -1);
	CHECK_FILE ("second", "one ++two three", -1);
	close_editor ();
	g_free (path);
	g_free (other);
	g_free (part);
}

/* Close the window like the window manager does */
static void close_window (GtkWidget *window)
{
	GdkEvent *event = gdk_event_new (GDK_DELETE);
	event->any.window = g_object_ref (gtk_widget_get_window (window));
	gtk_main_do_event (event);
	gdk_event_free (event);
}

#define QUESTION "closing\nSave modified file ?"
static gboolean answer_question (gpointer label)
{
	CLOSEBGL
	GtkWidget *question = find_shown (GTK_TYPE_LABEL, QUESTION), *button;
	if (question != NULL)
	{
		GtkWidget *dialog = gtk_widget_get_toplevel (question);
		CHECK (gtk_window_get_modal (GTK_WINDOW (dialog)));
		/* not possible now */
		close_window (GTK_WIDGET (DIALOG));
		CHECK (find_shown (GTK_TYPE_TEXT_VIEW, NULL) == GTK_WIDGET (editor));
		if (label == NULL)
			close_window (dialog);
		else
		{
			button = find_child (dialog, GTK_TYPE_LABEL, label);
			CHECK (button != NULL);
			gtk_button_clicked (GTK_BUTTON (gtk_widget_get_ancestor (button, GTK_TYPE_BUTTON)));
		}
		OPENBGL
		return FALSE;
	}
	OPENBGL
	return TRUE;
}

static gboolean is_open (void)
{
	return find_shown (GTK_TYPE_TEXT_VIEW, NULL) != NULL;
}

/* Changes are discarded only intentionally */
static void check_closing (void)
{
	guint i;
	gchar *path = file ("closing");
	for (i = 0; i < 3; i++)
	{
		g_print ("closing: %u\n", i);
		write_file ("closing", "text", -1);
		CHECK (open_file (path));
		type_text ("new ");
#define TRY_CLOSING(button) do { \
		g_timeout_add (100, answer_question, button); \
		if (i == 0) gtk_dialog_response (DIALOG, GTK_RESPONSE_CLOSE); \
		else if (i == 1) close_window (GTK_WIDGET (DIALOG)); \
		else { OPENBGL e2_action_run_simple_from ("command.quit", NULL, app.main_window); CLOSEBGL } \
		pump (); } while (0)
		TRY_CLOSING ("Edit");
		CHECK (is_open ());
		TRY_CLOSING (NULL);
		CHECK (is_open ());
		CHECK_TEXT ("new text", TRUE);
		CHECK_FILE ("closing", "text", -1);
		/* can't be saved */
		CHECK (g_unlink (path) == 0 && symlink ("closing", path) == 0);
		TRY_CLOSING ("Save");
		CHECK (is_open ());
		CHECK_TEXT ("new text", TRUE);
		CHECK (g_unlink (path) == 0);
		if (i < 2)
		{
			TRY_CLOSING ("Save");
			CHECK (!is_open ());
			CHECK_FILE ("closing", "new text", -1);
			CHECK (open_file (path));
			type_text ("more ");
			TRY_CLOSING ("Discard");
			CHECK (!is_open ());
			CHECK_FILE ("closing", "new text", -1);
		}
	}
	/* The last one is still open, and saved when quitting. */
	g_timeout_add (100, answer_question, "Save");
	g_free (path);
}

static const struct
{
	const gchar *name;
	void (*run) (void);
} checks[] =
{
	{"saving", check_saving},
	{"unwritable directory", check_unwritable_directory},
	{"line ends", check_line_ends},
	{"encodings", check_encodings},
	{"binary data", check_binary},
	{"timers", check_timers},
	{"keys", check_keys},
	{"highlighting", check_highlighting},
	{"undone changes", check_undo},
	{"replacing", check_replacing},
	{"reverting", check_reverting},
	{"saving as", check_saving_as},
	/* must be the last one */
	{"closing", check_closing},
};

static gboolean tick (gpointer data)
{
	/* the start directories are cleared at the end of the deferred start tasks */
	if (app.main_window == NULL || curr_view == NULL || e2_cl_options.pane1_path != NULL
		|| g_atomic_int_get (&curr_view->listcontrols.cd_working)
		|| g_atomic_int_get (&other_view->listcontrols.cd_working)
		|| g_atomic_int_get (&curr_view->listcontrols.refresh_working)
		|| g_atomic_int_get (&other_view->listcontrols.refresh_working))
		return TRUE;
	guint i;
	const gchar *only = g_getenv ("E2_EDITOR_CHECK");
	CLOSEBGL
	for (i = 0; i < G_N_ELEMENTS (checks); i++)
		if (only == NULL || strstr (checks[i].name, only) != NULL)
		{
			checks[i].run ();
			g_print ("%s: checked\n", checks[i].name);
		}
	OPENBGL
	g_print ("editor checks passed\n");
	e2_action_run_simple_from ("command.quit", NULL, app.main_window);
	return FALSE;
}

__attribute__ ((constructor)) static void schedule_check (void)
{
	unsetenv ("LD_PRELOAD");
	g_timeout_add (100, tick, NULL);
}
