/* Exercise the production viewer in a private application profile. */
#include "emelfm2.h"
#include "screenshot.h"
#include "e2_option.h"
#include "e2_fs.h"
#include "e2_view_dialog.h"
#include "e2_config_dialog.h"
#include "e2_button.h"
#include <glib/gstdio.h>
#include <pango/pangofc-font.h>
static GtkWidget *dialog, *view;
static guint step;
static gchar *root, *marker;
static gint64 wait_until;
static gint narrow_width, narrow_line_height;
static gint numbered_width, numbered_gutter;
static const struct
{
    const gchar *file, *patterns;
    gboolean enabled, wrap, at_end;
} opening_cases[] = {
    {"viewer.log", "*.log", TRUE, FALSE, TRUE},
    {"viewer.LOG", "*.log", TRUE, FALSE, TRUE},
    {"viewer.LoG", "*.log", TRUE, TRUE, TRUE},
    {"viewer.log", "*.log", FALSE, FALSE, FALSE},
    {"plain.txt", "*.log", TRUE, FALSE, FALSE},
    {"viewer.log", " ; ; ", TRUE, FALSE, FALSE},
    {"plain.txt", " ; *.OUT; *.TXT; ", TRUE, TRUE, TRUE},
    {"empty.log", "*.log", TRUE, FALSE, TRUE},
};
static guint opening_case;
static gboolean refreshed, positioned;
static GtkWidget *find (GtkWidget *widget, const gchar *name)
{
    if (!g_strcmp0 (gtk_widget_get_name (widget), name)) return widget;
    if (!GTK_IS_CONTAINER (widget)) return NULL;
    GList *children = gtk_container_get_children (GTK_CONTAINER (widget));
    GtkWidget *found = NULL;
    for (GList *p = children; p != NULL && found == NULL; p = p->next) found = find (p->data, name);
    g_list_free (children); return found;
}
static gboolean try_open_viewer (const gchar *name)
{
    gchar *path = g_build_filename (root, name, NULL);
#ifdef E2_VFS
    VPATH file = {path, NULL};
    gboolean opened = e2_view_dialog_create (&file);
#else
    gboolean opened = e2_view_dialog_create (path);
#endif
    g_free (path);
    if (!opened) return FALSE;
    GList *windows = gtk_window_list_toplevels ();
    dialog = view = NULL;
    for (GList *p = windows; p != NULL; p = p->next)
        if ((view = find (p->data, "file-viewer-text")) != NULL) { dialog = p->data; break; }
    g_list_free (windows);
    g_assert_nonnull (view);
    gtk_window_move (GTK_WINDOW (dialog), 0, 0);
    return TRUE;
}
static void open_viewer (const gchar *name)
{ g_assert_true (try_open_viewer (name)); }
static void close_viewer (void)
{
    gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
    dialog = view = NULL;
}
static void open_position_case (void)
{
    e2_option_bool_set ("dialog-view-open-at-end", opening_cases[opening_case].enabled);
    e2_option_str_set_direct (e2_option_get ("dialog-view-open-at-end-extensions"), (gchar *) opening_cases[opening_case].patterns);
    e2_option_bool_set ("dialog-view-wrap", opening_cases[opening_case].wrap);
    open_viewer (opening_cases[opening_case].file);
    wait_until = g_get_monotonic_time () + 5000000;
    refreshed = positioned = FALSE;
}
static gboolean position_ready (gboolean at_end)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark (buffer, &cursor, gtk_text_buffer_get_insert (buffer));
    GtkWidget *scroll = gtk_widget_get_ancestor (view, GTK_TYPE_SCROLLED_WINDOW);
    GtkAdjustment *vertical = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (scroll));
    gdouble expected = at_end ? MAX (0, gtk_adjustment_get_upper (vertical) - gtk_adjustment_get_page_size (vertical)) : 0;
    if (at_end) g_assert_true (gtk_text_iter_is_end (&cursor));
    else if (positioned && opening_case == 3)
    {
        g_assert_cmpint (gtk_text_iter_get_line (&cursor), ==, 50);
        GdkRectangle location;
        gtk_text_view_get_iter_location (GTK_TEXT_VIEW (view), &cursor, &location);
        expected = location.y;
    }
    else g_assert_true (gtk_text_iter_is_start (&cursor));
    if (ABS (gtk_adjustment_get_value (vertical) - expected) <= 1) return TRUE;
    if (g_get_monotonic_time () >= wait_until)
        g_printerr ("opening case %u, refreshed %d: scroll %.1f, expected %.1f\n",
            opening_case, refreshed, gtk_adjustment_get_value (vertical), expected);
    g_assert_cmpint (g_get_monotonic_time (), <, wait_until);
    return FALSE;
}
static void close_viewer_event (GdkEventType type)
{
    GtkWidget *remaining = dialog;
    g_signal_connect (dialog, "destroy", G_CALLBACK (gtk_widget_destroyed), &remaining);
    GdkEvent *event = gdk_event_new (type);
    event->any.window = g_object_ref (gtk_widget_get_window (dialog));
    if (type == GDK_KEY_PRESS)
    {
        event->key.keyval = gdk_keyval_from_name ("Escape");
#ifdef USE_GTK3_0
        GdkDeviceManager *manager = gdk_display_get_device_manager (gtk_widget_get_display (dialog));
        gdk_event_set_device (event, gdk_device_get_associated_device (gdk_device_manager_get_client_pointer (manager)));
#endif
    }
    gtk_main_do_event (event);
    gdk_event_free (event);
    g_assert_null (remaining);
    dialog = view = NULL;
}
static void capture (const gchar *name)
{
    const gchar *directory = g_getenv ("E2_VIEWER_CAPTURE_DIR");
    if (directory == NULL) return;
    g_assert_cmpint (g_mkdir_with_parents (directory, 0700), ==, 0);
    GtkAllocation size; gtk_widget_get_allocation (dialog, &size);
    GdkWindow *window = gtk_widget_get_window (dialog);
    GdkPixbuf *pixels = e2_test_capture_window (window, 0, 0, size.width, size.height);
    gchar *path = g_build_filename (directory, name, NULL);
    if (pixels != NULL) { gdk_pixbuf_save (pixels, path, "png", NULL, NULL); g_object_unref (pixels); }
    g_free (path);
}
static gchar *content (void)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds (buffer, &start, &end);
    return gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
}
typedef struct
{
    const gchar *name;
    gboolean expected, answered;
    gint response;
} SizeWarning;
#define WARNING_ESCAPE 1
static gboolean answer_size_warning (gpointer data)
{
    SizeWarning *test = data;
    NEEDCLOSEBGL
    GList *windows = gtk_window_list_toplevels ();
    GtkWidget *warning = NULL;
    for (GList *p = windows; p != NULL; p = p->next)
        if (!g_strcmp0 (gtk_widget_get_name (p->data), "file-viewer-size-warning"))
        { warning = p->data; break; }
    g_list_free (windows);
    if (warning == NULL) { NEEDOPENBGL return TRUE; }
    g_assert_true (test->expected);
    g_assert_true (gtk_widget_get_mapped (warning));
    g_assert_true (gtk_window_get_modal (GTK_WINDOW (warning)));
    g_assert_true (gtk_window_get_default_widget (GTK_WINDOW (warning)) ==
        gtk_dialog_get_widget_for_response (GTK_DIALOG (warning), GTK_RESPONSE_CANCEL));
    GtkWidget *label = g_object_get_data (G_OBJECT (warning), "e2-dialog-label");
    g_assert_nonnull (strstr (gtk_label_get_text (GTK_LABEL (label)), test->name));
    test->answered = TRUE;
    if (test->response == WARNING_ESCAPE)
    {
        GdkEventKey event = {0};
        event.type = GDK_KEY_PRESS;
        event.keyval = gdk_keyval_from_name ("Escape");
        gboolean handled = FALSE;
        g_signal_emit_by_name (warning, "key-press-event", &event, &handled);
        g_assert_true (handled);
    }
    else gtk_dialog_response (GTK_DIALOG (warning), test->response);
    NEEDOPENBGL
    return FALSE;
}
static void check_size_case (const gchar *name, gboolean warning, gint response)
{
    SizeWarning test = { name, warning, FALSE, response };
    guint source = g_timeout_add (25, answer_size_warning, &test);
    gboolean opened = try_open_viewer (name);
    if (!test.answered) g_source_remove (source);
    g_assert_cmpint (test.answered, ==, warning);
    g_assert_cmpint (opened, ==, !warning || response == GTK_RESPONSE_YES);
    if (opened) close_viewer ();
}
static void check_size_warning (void)
{
    g_assert_cmpint (e2_option_int_get ("dialog-view-size-limit"), ==, 128);
    g_assert_cmpstr (e2_option_get ("dialog-view-size-limit")->group, ==, "interface.file viewer");
    /* Sparse files exercise the default and 64-bit sizes without reading them. */
    check_size_case ("large 100% <notes> & 日本語.txt", TRUE, GTK_RESPONSE_CANCEL);
    check_size_case ("large-link.txt", TRUE, WARNING_ESCAPE);
    e2_option_int_set ("dialog-view-size-limit", 4096);
    check_size_case ("five-gb.txt", TRUE, GTK_RESPONSE_DELETE_EVENT);
    check_size_case ("plain.txt", FALSE, GTK_RESPONSE_CANCEL);

    e2_option_int_set ("dialog-view-size-limit", 1);
    check_size_case ("below-limit.txt", FALSE, GTK_RESPONSE_CANCEL);
    check_size_case ("at-limit.txt", FALSE, GTK_RESPONSE_CANCEL);
    check_size_case ("over-limit.txt", TRUE, GTK_RESPONSE_CANCEL);
    check_size_case ("over-limit.txt", TRUE, GTK_RESPONSE_YES);
    e2_option_int_set ("dialog-view-size-limit", 2);
    check_size_case ("over-limit.txt", FALSE, GTK_RESPONSE_CANCEL);

    e2_option_int_set ("dialog-view-size-limit", 1);
    open_viewer ("growing.txt");
    gchar *path = g_build_filename (root, "over-limit.txt", NULL);
    gchar *large;
    gsize length;
    g_assert_true (g_file_get_contents (path, &large, &length, NULL));
    g_free (path);
    path = g_build_filename (root, "growing.txt", NULL);
    g_assert_true (g_file_set_contents (path, large, length, NULL));
    g_free (path);
    const gint responses[] = { GTK_RESPONSE_CANCEL, GTK_RESPONSE_YES };
    for (guint i = 0; i < G_N_ELEMENTS (responses); i++)
    {
        SizeWarning test = { "growing.txt", TRUE, FALSE, responses[i] };
        g_timeout_add (25, answer_size_warning, &test);
        GtkWidget *original = view;
        gtk_button_clicked (GTK_BUTTON (gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), E2_RESPONSE_REFRESH)));
        g_assert_true (test.answered);
        g_assert_true (find (dialog, "file-viewer-text") == original);
        gchar *text = content ();
        g_assert_cmpstr (text, ==, i == 0 ? "before refresh\n" : large);
        g_free (text);
    }
    g_free (large);
    close_viewer ();
    e2_option_int_set ("dialog-view-size-limit", 128);
}
static void font_is (const gchar *family, const gchar *file)
{
    PangoContext *context = gtk_widget_get_pango_context (view);
    const PangoFontDescription *description = pango_context_get_font_description (context);
    g_assert_cmpstr (pango_font_description_get_family (description), ==, family);
    if (file != NULL)
    {
        PangoFont *font = pango_context_load_font (context, description);
        g_assert_true (PANGO_IS_FC_FONT (font));
        FcChar8 *path = NULL;
        g_assert_cmpint (FcPatternGetString (pango_fc_font_get_pattern (PANGO_FC_FONT (font)), FC_FILE, 0, &path), ==, FcResultMatch);
        g_assert_true (g_str_has_suffix ((const gchar *)path, file));
        const gchar *expected = g_getenv ("E2_VIEWER_EXPECT_FONT_DIR");
        if (expected != NULL)
        {
            gchar *canonical = g_canonicalize_filename ((const gchar *)path, NULL);
            g_assert_true (g_str_has_prefix (canonical, expected));
            g_free (canonical);
        }
        g_object_unref (font);
    }
}
static void coords (gint offset, gint *x, gint *y)
{
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_offset (gtk_text_view_get_buffer (GTK_TEXT_VIEW (view)), &iter, offset);
    GdkRectangle rect;
    gtk_text_view_get_iter_location (GTK_TEXT_VIEW (view), &iter, &rect);
    gtk_text_view_buffer_to_window_coords (GTK_TEXT_VIEW (view), GTK_TEXT_WINDOW_TEXT,
        rect.x + MAX (1, rect.width / 2), rect.y + rect.height / 2, x, y);
}
static void event (GdkEventType type, gint x, gint y, GdkModifierType state)
{
    GdkEvent *e = gdk_event_new (type);
    GdkWindow *window = gtk_text_view_get_window (GTK_TEXT_VIEW (view), GTK_TEXT_WINDOW_TEXT);
    if (type == GDK_MOTION_NOTIFY)
    {
        e->motion.window = g_object_ref (window); e->motion.x = x; e->motion.y = y;
        e->motion.state = state; e->motion.time = GDK_CURRENT_TIME;
    }
    else
    {
        e->button.window = g_object_ref (window); e->button.x = x; e->button.y = y;
        e->button.state = state; e->button.button = 1; e->button.time = GDK_CURRENT_TIME;
    }
#ifdef USE_GTK3_0
    GdkDeviceManager *manager = gdk_display_get_device_manager (gtk_widget_get_display (view));
    gdk_event_set_device (e, gdk_device_manager_get_client_pointer (manager));
#endif
    gtk_main_do_event (e); gdk_event_free (e);
}
static void click (gint extra, gboolean drag, GdkModifierType modifier)
{
    gint x, y; coords (2, &x, &y); x += extra;
    event (GDK_BUTTON_PRESS, x, y, modifier);
    if (drag) { x += 40; event (GDK_MOTION_NOTIFY, x, y, GDK_BUTTON1_MASK); }
    event (GDK_BUTTON_RELEASE, x, y, modifier);
}
static gint check_text_width (void)
{
    GtkWidget *scroll = gtk_widget_get_ancestor (view, GTK_TYPE_SCROLLED_WINDOW);
    GtkAllocation window, area;
    GdkRectangle visible;
    gint x, y;
    gtk_widget_get_allocation (dialog, &window);
    gtk_widget_get_allocation (scroll, &area);
    g_assert_true (gtk_widget_translate_coordinates (scroll, dialog, 0, 0, &x, &y));
    /* Allow the dialog borders, scrollbar and line-number gutter, but no
     * unused region between the document and the window's right edge. */
    g_assert_cmpint (x, >=, 0);
    g_assert_cmpint (x, <, 24);
    g_assert_cmpint (window.width - x - area.width, >=, 0);
    g_assert_cmpint (window.width - x - area.width, <, 24);
    gtk_text_view_get_visible_rect (GTK_TEXT_VIEW (view), &visible);
    gint gutter = gtk_text_view_get_border_window_size (GTK_TEXT_VIEW (view), GTK_TEXT_WINDOW_LEFT);
    g_assert_cmpint (visible.width, >, area.width - gutter - 40);
    return visible.width;
}
static gint long_line_height (void)
{
    GtkTextIter iter;
    gint y, height;
    gtk_text_buffer_get_iter_at_line (gtk_text_view_get_buffer (GTK_TEXT_VIEW (view)), &iter, 2);
    gtk_text_view_get_line_yrange (GTK_TEXT_VIEW (view), &iter, &y, &height);
    return height;
}
static gint character_width (void)
{
    PangoLayout *layout = gtk_widget_create_pango_layout (view, "M");
    gint width;
    pango_layout_get_pixel_size (layout, &width, NULL);
    g_object_unref (layout);
    return width;
}
static gint check_opening_width (gboolean scrolls)
{
    GtkWidget *scroll = gtk_widget_get_ancestor (view, GTK_TYPE_SCROLLED_WINDOW);
    GtkAdjustment *horizontal = gtk_scrolled_window_get_hadjustment (GTK_SCROLLED_WINDOW (scroll));
    GtkAllocation size;
    gtk_widget_get_allocation (dialog, &size);
    /* The 80-column opening limit applies to the text, excluding the gutter,
     * scrollbar and borders. Longer unwrapped lines must still scroll. */
    g_assert_cmpint (check_text_width (), >=, 80 * character_width ());
    g_assert_cmpint (check_text_width (), <, 81 * character_width ());
    gdouble excess = gtk_adjustment_get_upper (horizontal) - gtk_adjustment_get_page_size (horizontal);
    if (scrolls) g_assert_cmpfloat (excess, >, 0);
    else g_assert_cmpfloat (excess, <=, 0);
    g_assert_cmpint (gtk_widget_get_mapped (gtk_scrolled_window_get_hscrollbar (GTK_SCROLLED_WINDOW (scroll))), ==, scrolls);
    return size.width;
}
/* Compare actual widget positions after the window manager has resized the
 * viewer. Checking requisitions alone would miss the collapsed filename bug. */
static void check_layout (gboolean wrapped)
{
    check_text_width ();
    GtkWidget *encoding = find (dialog, "file-viewer-encoding");
    GtkWidget *info = find (dialog, "file-viewer-info");
    GtkWidget *toggle = g_object_get_data (G_OBJECT (view), "viewer-wrap-toggle");
    g_assert_null (gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE));
    const gint responses[] = {E2_RESPONSE_FIND, E2_RESPONSE_USER3, E2_RESPONSE_USER4, E2_RESPONSE_REFRESH};
    for (guint i = 0; i < G_N_ELEMENTS (responses); i++)
    {
        GtkWidget *action = gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), responses[i]);
        g_assert_nonnull (action);
        g_assert_nonnull (find (action, "GtkImage"));
        g_assert_null (find (action, "GtkLabel"));
        g_assert_true (gtk_widget_get_has_tooltip (action));
        const gchar *name = atk_object_get_name (gtk_widget_get_accessible (action));
        g_assert_nonnull (name);
        g_assert_cmpstr (name, !=, "");
    }
    GtkWidget *find_button = gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), E2_RESPONSE_FIND);
    GtkWidget *filename = g_object_get_data (G_OBJECT (dialog), "e2-dialog-label");
    GtkAllocation size, title, combo, button, wrap_size;
    gtk_widget_get_allocation (dialog, &size);
    gtk_widget_get_allocation (filename, &title);
    gtk_widget_get_allocation (encoding, &combo);
    gtk_widget_get_allocation (find_button, &button);
    gtk_widget_get_allocation (toggle, &wrap_size);
    gint x, button_x, wrap_x, encoding_y, button_y, wrap_y, info_y;
    g_assert_true (gtk_widget_translate_coordinates (encoding, dialog, 0, 0, &x, &encoding_y));
    g_assert_true (gtk_widget_translate_coordinates (find_button, dialog, 0, 0, &button_x, &button_y));
    g_assert_true (gtk_widget_translate_coordinates (toggle, dialog, 0, 0, &wrap_x, &wrap_y));
    /* Allow theme borders around buttons, but no extra layout gap. */
    g_assert_cmpint (button_x - wrap_x - wrap_size.width, >=, 0);
    g_assert_cmpint (button_x - wrap_x - wrap_size.width, <=, 6);
    g_assert_true (gtk_widget_translate_coordinates (info, dialog, 0, 0, &x, &info_y));
    g_assert_cmpint (title.width, >, size.width - 60);
    g_assert_cmpint (ABS (wrap_y - button_y), <, button.height);
    g_assert_cmpint (ABS (encoding_y - info_y), <, combo.height);
    g_assert_false (pango_layout_is_ellipsized (gtk_label_get_layout (GTK_LABEL (info))));
    if (wrapped) g_assert_cmpint (button_y, >=, encoding_y + combo.height);
    else g_assert_cmpint (ABS (encoding_y + combo.height / 2 - button_y - button.height / 2), <=, 2);
    g_assert_cmpint (button_y + button.height, <=, size.height);
    gchar *expected = g_build_filename (root, "100% <notes> & longer file viewer filename.txt", NULL);
    g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (filename)), ==, expected);
    g_assert_cmpint (pango_layout_is_ellipsized (gtk_label_get_layout (GTK_LABEL (filename))), ==, wrapped);
    g_free (expected);
}
static gboolean syntax_colored (const gchar *needle)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds (buffer, &a, &b);
    gchar *text = gtk_text_buffer_get_text (buffer, &a, &b, TRUE);
    const gchar *token = strstr (text, needle);
    g_assert_nonnull (token);
    gtk_text_buffer_get_iter_at_offset (buffer, &a, g_utf8_pointer_to_offset (text, token));
    GSList *tags = gtk_text_iter_get_tags (&a);
    gboolean colored = FALSE;
    for (GSList *p = tags; p != NULL; p = p->next)
    {
        gboolean set;
        g_object_get (p->data, "foreground-set", &set, NULL);
        colored |= set;
    }
    g_slist_free (tags);
    g_free (text);
    return colored;
}
static void check_syntax (void)
{
    g_assert_cmpstr (e2_option_get ("dialog-view-syntax-highlighting")->group, ==, "interface.file viewer");
    g_assert_true (e2_option_bool_get ("dialog-view-syntax-highlighting"));
    open_viewer ("syntax.c");
    g_assert_false (gtk_text_view_get_editable (GTK_TEXT_VIEW (view)));
    g_assert_true (syntax_colored ("return"));
    GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds (buffer, &a, &b);
    GtkTextTag *match = gtk_text_buffer_create_tag (buffer, "syntax-test-match", "background", "yellow", NULL);
    gtk_text_buffer_apply_tag (buffer, match, &a, &b);
    e2_option_bool_set ("dialog-view-syntax-highlighting", FALSE);
    g_assert_false (syntax_colored ("return"));
    g_assert_true (gtk_text_iter_has_tag (&a, match));
    g_assert_true (syntax_colored ("https://")); /* Link colours survive the toggle. */
    e2_option_bool_set ("dialog-view-syntax-highlighting", TRUE);
    g_assert_true (syntax_colored ("return"));
    gchar *path = g_build_filename (root, "syntax.c", NULL);
    g_file_set_contents (path, "/* 世界 */\nint main(void) { return 7; }\n", -1, NULL);
    g_free (path);
    gtk_button_clicked (GTK_BUTTON (gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), E2_RESPONSE_REFRESH)));
    g_assert_true (syntax_colored ("return"));
    close_viewer ();
    /* Closing a viewer must detach its option hook. */
    e2_option_bool_set ("dialog-view-syntax-highlighting", FALSE);
    open_viewer ("syntax.py");
    g_assert_false (syntax_colored ("return"));
    e2_option_bool_set ("dialog-view-syntax-highlighting", TRUE);
    g_assert_true (syntax_colored ("return"));
    GtkWidget *encoding = find (dialog, "file-viewer-encoding");
    gtk_combo_box_set_active (GTK_COMBO_BOX (encoding), 2); /* UTF-16LE */
    g_assert_true (syntax_colored ("return"));
    close_viewer ();
    open_viewer ("binary.c");
    g_assert_false (syntax_colored ("return"));
    close_viewer ();
    open_viewer ("art.c");
    g_assert_false (syntax_colored ("return"));
    close_viewer ();
}
static gboolean over_link (gint x, gint y)
{
    event (GDK_MOTION_NOTIFY, x, y, 0);
    GdkCursor *cursor = gdk_window_get_cursor (gtk_text_view_get_window (GTK_TEXT_VIEW (view), GTK_TEXT_WINDOW_TEXT));
    return gdk_cursor_get_cursor_type (cursor) == GDK_HAND2;
}
/* The place of a character in the window. */
static GdkRectangle cell_at (gint offset)
{
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_offset (gtk_text_view_get_buffer (GTK_TEXT_VIEW (view)), &iter, offset);
    GdkRectangle cell;
    gtk_text_view_get_iter_location (GTK_TEXT_VIEW (view), &iter, &cell);
    gtk_text_view_buffer_to_window_coords (GTK_TEXT_VIEW (view), GTK_TEXT_WINDOW_TEXT, cell.x, cell.y, &cell.x, &cell.y);
    return cell;
}
/* Offset and length of some text in the viewer. */
static gint find_text (const gchar *needle, gint *length)
{
    gchar *text = content ();
    const gchar *found = strstr (text, needle);
    g_assert_nonnull (found);
    gint offset = g_utf8_pointer_to_offset (text, found);
    if (length != NULL) *length = g_utf8_strlen (needle, -1);
    g_free (text);
    return offset;
}
/* The browser has to be called just once, with the URL as its only argument. */
static void expect_opened (const gchar *uri)
{
    gint64 deadline = g_get_monotonic_time () + 5000000;
    gchar *expected = g_strdup_printf ("1\n%s\n", uri), *opened = NULL;
    while (g_get_monotonic_time () < deadline)
    {
        g_free (opened); opened = NULL;
        if (g_file_get_contents (marker, &opened, NULL, NULL) && strlen (opened) >= strlen (expected)) break;
        g_usleep (2000);
    }
    g_assert_cmpstr (opened, ==, expected);
    g_free (opened); g_free (expected);
    g_unlink (marker);
}
static void click_at (gint x, gint y)
{
    event (GDK_BUTTON_PRESS, x, y, 0);
    event (GDK_BUTTON_RELEASE, x, y, GDK_BUTTON1_MASK);
}
/* GTK2 looks for the real pointer while it selects text. */
static void move_pointer (gint x, gint y)
{
    gint left, top;
    gdk_window_get_origin (gtk_text_view_get_window (GTK_TEXT_VIEW (view), GTK_TEXT_WINDOW_TEXT), &left, &top);
    GdkDisplay *display = gtk_widget_get_display (view);
#ifdef USE_GTK3_0
    GdkDeviceManager *manager = gdk_display_get_device_manager (display);
    gdk_device_warp (gdk_device_manager_get_client_pointer (manager), gtk_widget_get_screen (view), left + x, top + y);
#else
    gdk_display_warp_pointer (display, gtk_widget_get_screen (view), left + x, top + y);
#endif
    gdk_display_sync (display);
}
/* A click on a link must not leave the view selecting text or keeping the input
 * for itself, and the next click has to work as well. */
static void check_link_release (void)
{
    const gchar *links[] = {"https://first.test/", "https://second.test/"};
    open_viewer ("links.txt");
    GdkRectangle text = cell_at (find_text ("nothing here", NULL));
    for (guint i = 0; i < 4; i++)
    {
        GdkRectangle link = cell_at (find_text (links[i % 2], NULL));
        click_at (link.x + 1, link.y + link.height / 2);
        expect_opened (links[i % 2]);
        g_assert_true (gtk_grab_get_current () != view);
        if (i < 2) continue;    /* The pointer needn't move between two clicks. */
        move_pointer (text.x + 40, text.y + 4);
        event (GDK_MOTION_NOTIFY, text.x + 40, text.y + 4, 0);
        g_assert_false (gtk_text_buffer_get_has_selection (gtk_text_view_get_buffer (GTK_TEXT_VIEW (view))));
    }
    close_viewer ();
}
/* Links react in the whole box of their text and closely around it, whatever
 * the shape of their characters is, but not in the blank space beyond that. */
static void check_link_box (void)
{
    const gchar *links[] = {"https://first.test/", "https://second.test/", "https://third.test/", "https://wrapped.test/"};
    open_viewer ("links.txt");
    gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (view), GTK_WRAP_CHAR);
    WAIT_FOR_EVENTS
    for (guint i = 0; i < G_N_ELEMENTS (links); i++)
    {
        gint length, start = find_text (links[i], &length);
        if (i == 3) length += 200;
        for (gint offset = start; offset < start + length; offset++)
        {
            GdkRectangle cell = cell_at (offset);
            g_assert_cmpint (cell.width, >, 0);
            for (gint x = cell.x - 2; x < cell.x + cell.width + 2; x++)
                g_assert_true (over_link (x, cell.y + cell.height / 2));
            for (gint y = cell.y - 2; y < cell.y + cell.height + 2; y++)
                g_assert_true (over_link (cell.x + cell.width / 2, y));
        }
        GdkRectangle first = cell_at (start), last = cell_at (start + length - 1);
        if (i == 3) g_assert_cmpint (last.y, >, first.y);
        /* Between the first two links is only a space. */
        g_assert_false (over_link (last.x + last.width + 4, last.y + last.height / 2));
        click_at (first.x + first.width - 1, first.y);
        gchar *tail = g_strnfill (i == 3 ? 200 : 0, 'x'), *uri = g_strconcat (links[i], tail, NULL);
        expect_opened (uri);
        click_at (last.x + last.width - 1, last.y + last.height - 1);
        expect_opened (uri);
        g_free (tail); g_free (uri);
    }
    GdkRectangle text = cell_at (find_text ("nothing here", NULL));
    for (gint y = text.y + 4; y < text.y + text.height; y++) g_assert_false (over_link (text.x + 1, y));
    close_viewer ();
}
/* The pointer hardly ever stands completely still during a click. */
static void check_link_movement (void)
{
    open_viewer ("links.txt");
    GdkRectangle link = cell_at (find_text ("first.test/", NULL));
    gint y = link.y + link.height / 2;
    for (gint x = link.x; x < link.x + link.width; x++) for (gint move = -2; move <= 2; move += 4)
    {
        move_pointer (x, y);
        event (GDK_BUTTON_PRESS, x, y, 0);
        move_pointer (x + move, y);
        event (GDK_MOTION_NOTIFY, x + move, y, GDK_BUTTON1_MASK);
        event (GDK_BUTTON_RELEASE, x + move, y, GDK_BUTTON1_MASK);
        expect_opened ("https://first.test/");
        g_assert_false (gtk_text_buffer_get_has_selection (gtk_text_view_get_buffer (GTK_TEXT_VIEW (view))));
    }
    close_viewer ();
}
/* The directory which was current so far may have been deleted by anyone. A
 * browser, and some other programs, don't work without one. */
static void delete_current_directory (void)
{
    gchar *directory = g_build_filename (root, "deleted", NULL);
    g_assert_cmpint (g_mkdir (directory, 0700), ==, 0);
    g_assert_cmpint (g_chdir (directory), ==, 0);
    g_assert_cmpint (g_rmdir (directory), ==, 0);
    g_free (directory);
}
static void check_link_directory (void)
{
    gchar *directory = g_get_current_dir ();
    open_viewer ("links.txt");
    GdkRectangle link = cell_at (find_text ("https://first.test/", NULL));
    for (gint custom = 1; custom >= 0; custom--)
    {
        e2_option_bool_set ("dialog-view-custom-browser", custom);
        delete_current_directory ();
        click_at (link.x + 1, link.y + 1);
        expect_opened ("https://first.test/");
    }
    e2_option_bool_set ("dialog-view-custom-browser", TRUE);
    close_viewer ();
    delete_current_directory ();
    gpointer output;
    g_assert_true (e2_fs_get_command_output ("/bin/pwd", &output));
    g_free (output);
    g_assert_cmpint (g_chdir (directory), ==, 0);
    g_free (directory);
}
static void check_find_tip (const gchar *text)
{
    GtkWidget *button = gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), E2_RESPONSE_FIND);
    g_assert_cmpstr (g_object_get_data (G_OBJECT (button), "_e2-tiptext"), ==, text);
}

static gboolean tick (gpointer data)
{
    if (curr_view == NULL || curr_view->dir[0] == 0 || g_atomic_int_get (&curr_view->listcontrols.cd_working)) return TRUE;
    CLOSEBGL
    switch (step)
    {
        case 0:
            root = g_strdup (g_getenv ("E2_VIEWER_TEST")); marker = g_build_filename (root, "opened", NULL);
            g_assert_cmpstr (e2_option_get ("dialog-view-ascii-art")->group, ==, "interface.file viewer");
            g_assert_cmpint (e2_option_sel_get ("dialog-view-ascii-art-scope"), ==, 0);
            g_assert_cmpstr (e2_option_str_get ("dialog-view-ascii-art-extensions"), ==, "*.nfo; *.asc");
            g_assert_cmpstr (e2_option_get ("dialog-view-open-at-end")->group, ==, "interface.file viewer");
            g_assert_true (e2_option_bool_get ("dialog-view-open-at-end"));
            g_assert_cmpstr (e2_option_str_get ("dialog-view-open-at-end-extensions"), ==, "*.log");
            e2_option_bool_set ("dialog-view-use-font", TRUE);
            e2_option_str_set_direct (e2_option_get ("dialog-view-font"), "DejaVu Sans Mono 11");
            e2_option_bool_set ("dialog-view-line-numbers", TRUE);
            e2_option_bool_set ("dialog-view-custom-browser", TRUE);
            e2_option_bool_set ("dialog-view-wrap", FALSE);
            e2_option_sel_set ("dialog-button-icons", 2);
            e2_option_int_set ("dialog-view-max-width", 40);
            e2_option_color_set_str ("dialog-view-foreground", "#eeeecc");
            e2_option_color_set_str ("dialog-view-background", "#202030");
            e2_option_color_set_str ("dialog-view-link-color", "#00ff66");
            gchar *browser = g_build_filename (root, "fake browser", NULL);
            e2_option_str_set_direct (e2_option_get ("dialog-view-browser"), browser); g_free (browser);
            check_syntax ();
            check_link_release ();
            check_link_box ();
            check_link_movement ();
            check_link_directory ();
            check_size_warning ();
            open_viewer ("plain.txt");
            gtk_window_resize (GTK_WINDOW (dialog), 1000, 500);
            break;
        case 1:
        {
            font_is ("DejaVu Sans Mono", NULL);
            gchar *text = content ();
            g_assert_true (g_str_has_prefix (text, "https://example.test/a?x=$(id)&b=1\n"));
            g_assert_nonnull (strstr (text, "日本語"));
            g_free (text);
            gint gutter = gtk_text_view_get_border_window_size (GTK_TEXT_VIEW (view), GTK_TEXT_WINDOW_LEFT);
            g_assert_cmpint (gutter, >, 0);
            PangoLayout *layout = gtk_widget_create_pango_layout (view, "M");
            gint width; pango_layout_get_pixel_size (layout, &width, NULL); g_object_unref (layout);
            g_assert_cmpint (check_text_width (), >, 40 * width);
            GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
            GtkTextTag *link = gtk_text_tag_table_lookup (gtk_text_buffer_get_tag_table (buffer), "viewer-link");
            GdkColor *color;
            g_object_get (link, "foreground-gdk", &color, NULL);
            g_assert_cmpint (color->green, ==, 65535); g_assert_cmpint (color->red, ==, 0);
            gdk_color_free (color);
            click (0, FALSE, 0);
            wait_until = g_get_monotonic_time () + 5000000;
            break;
        }
        case 2:
        {
            if (!g_file_test (marker, G_FILE_TEST_EXISTS))
            { g_assert_cmpint (g_get_monotonic_time (), <, wait_until); goto wait; }
            gchar *opened; g_assert_true (g_file_get_contents (marker, &opened, NULL, NULL));
            g_assert_cmpstr (opened, ==, "1\nhttps://example.test/a?x=$(id)&b=1\n"); g_free (opened);
            g_unlink (marker);
            click (0, TRUE, 0);
            click (0, FALSE, GDK_SHIFT_MASK);
            gint x, y; coords (31, &x, &y);
            event (GDK_BUTTON_PRESS, x + 80, y, 0); event (GDK_BUTTON_RELEASE, x + 80, y, 0);
            wait_until = g_get_monotonic_time () + 400000;
            break;
        }
        case 3:
            if (g_get_monotonic_time () < wait_until) goto wait;
            g_assert_false (g_file_test (marker, G_FILE_TEST_EXISTS));
            e2_option_bool_set ("dialog-view-custom-browser", FALSE);
            click (0, FALSE, 0);
            wait_until = g_get_monotonic_time () + 5000000;
            break;
        case 4:
            if (!g_file_test (marker, G_FILE_TEST_EXISTS))
            { g_assert_cmpint (g_get_monotonic_time (), <, wait_until); goto wait; }
            g_unlink (marker);
            close_viewer (); open_viewer ("pc.nfo");
            break;
        case 5:
        {
            check_text_width ();
            font_is ("PxPlus IBM VGA 8x16", "IBM_VGA_8x16.ttf");
            capture ("pc.png");
            g_assert_cmpint (gtk_text_view_get_wrap_mode (GTK_TEXT_VIEW (view)), ==, GTK_WRAP_NONE);
            gchar *text = content (); g_assert_nonnull (strstr (text, "╔═══╗")); g_free (text);
            g_assert_nonnull (strstr (gtk_label_get_text (GTK_LABEL (find (dialog, "file-viewer-info"))), "CP437"));
            close_viewer (); open_viewer ("amiga.nfo");
            break;
        }
        case 6:
        {
            check_text_width ();
            font_is ("Topaz a600a1200a400", "Topaz_a1200.ttf");
            capture ("amiga.png");
            gchar *text = content (); g_assert_nonnull (strstr (text, "ÆØØØ")); g_free (text);
            GtkWidget *encoding = find (dialog, "file-viewer-encoding");
            gtk_combo_box_set_active (GTK_COMBO_BOX (encoding), 6);
            text = content (); g_assert_null (strstr (text, "ÆØØØ")); g_free (text);
            gtk_combo_box_set_active (GTK_COMBO_BOX (encoding), 0);
            text = content (); g_assert_nonnull (strstr (text, "ÆØØØ")); g_free (text);
            close_viewer ();
            e2_option_bool_set ("dialog-view-ascii-art", FALSE);
            e2_option_bool_set ("dialog-view-links", FALSE);
            e2_option_bool_set ("dialog-view-line-numbers", FALSE);
            open_viewer ("plain.txt");
            break;
        }
        case 7:
            g_assert_cmpint (gtk_text_view_get_border_window_size (GTK_TEXT_VIEW (view), GTK_TEXT_WINDOW_LEFT), ==, 0);
            click (0, FALSE, 0);
            wait_until = g_get_monotonic_time () + 400000;
            break;
        case 8:
            if (g_get_monotonic_time () < wait_until) goto wait;
            g_assert_false (g_file_test (marker, G_FILE_TEST_EXISTS));
            close_viewer (); open_viewer ("pc.nfo");
            break;
        case 9:
            font_is ("DejaVu Sans Mono", NULL);
            close_viewer (); open_viewer ("utf16.txt");
            break;
        case 10:
        {
            gchar *text = content (); g_assert_cmpstr (text, ==, "Hello 世界\nlast line\n"); g_free (text);
            close_viewer ();
            open_viewer ("100% <notes> & longer file viewer filename.txt");
            gtk_window_resize (GTK_WINDOW (dialog), 1000, 500);
            break;
        }
        case 11:
        {
            check_layout (FALSE);
            capture ("layout-wide.png");
            GtkWidget *toggle = g_object_get_data (G_OBJECT (view), "viewer-wrap-toggle");
            gtk_button_clicked (GTK_BUTTON (toggle));
            g_assert_cmpint (gtk_text_view_get_wrap_mode (GTK_TEXT_VIEW (view)), ==, GTK_WRAP_WORD);
            gtk_button_clicked (GTK_BUTTON (toggle));
            g_assert_cmpint (gtk_text_view_get_wrap_mode (GTK_TEXT_VIEW (view)), ==, GTK_WRAP_NONE);
            gtk_window_resize (GTK_WINDOW (dialog), 360, 500);
            break;
        }
        case 12:
            check_layout (TRUE);
            capture ("layout-narrow.png");
            gtk_window_resize (GTK_WINDOW (dialog), 1000, 500);
            break;
        case 13:
            check_layout (FALSE);
            check_find_tip ("Show the search options bar");
            /* Moving the action area must preserve the Find and Hide responses. */
            gtk_button_clicked (GTK_BUTTON (gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), E2_RESPONSE_FIND)));
            break;
        case 14:
            check_layout (FALSE);
            g_assert_true (gtk_widget_get_mapped (gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), E2_RESPONSE_USER3)));
            check_find_tip ("Find the next match");
            gtk_button_clicked (GTK_BUTTON (gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), E2_RESPONSE_USER3)));
            break;
        case 15:
            g_assert_false (gtk_widget_get_mapped (gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), E2_RESPONSE_USER3)));
            check_find_tip ("Show the search options bar");
            /* That can be done again with the keyboard. */
            gtk_dialog_response (GTK_DIALOG (dialog), E2_RESPONSE_USER3);
            check_find_tip ("Show the search options bar");
            close_viewer_event (GDK_KEY_PRESS);
            e2_option_bool_set ("dialog-view-wrap", TRUE);
            open_viewer ("plain.txt");
            gtk_window_resize (GTK_WINDOW (dialog), 600, 500);
            break;
        case 16:
            narrow_width = check_text_width ();
            narrow_line_height = long_line_height ();
            gtk_window_resize (GTK_WINDOW (dialog), 1200, 700);
            break;
        case 17:
            g_assert_cmpint (check_text_width (), >, narrow_width + 500);
            g_assert_cmpint (long_line_height (), <, narrow_line_height);
            capture ("text-wide.png");
            gtk_window_resize (GTK_WINDOW (dialog), 600, 500);
            break;
        case 18:
            g_assert_cmpint (check_text_width (), ==, narrow_width);
            g_assert_cmpint (long_line_height (), ==, narrow_line_height);
            close_viewer ();
            e2_option_bool_set ("dialog-view-ascii-art", TRUE);
            e2_option_sel_set ("dialog-view-ascii-art-scope", 1);
            open_viewer ("pc.NFO");
            break;
        case 19:
            font_is ("PxPlus IBM VGA 8x16", "IBM_VGA_8x16.ttf");
            g_assert_cmpint (gtk_text_view_get_wrap_mode (GTK_TEXT_VIEW (view)), ==, GTK_WRAP_NONE);
            close_viewer (); open_viewer ("amiga.aSc");
            break;
        case 20:
            font_is ("Topaz a600a1200a400", "Topaz_a1200.ttf");
            close_viewer (); open_viewer ("art.txt");
            break;
        case 21:
        {
            font_is ("DejaVu Sans Mono", NULL);
            g_assert_cmpint (gtk_text_view_get_wrap_mode (GTK_TEXT_VIEW (view)), ==, GTK_WRAP_WORD);
            GtkWidget *encoding = find (dialog, "file-viewer-encoding");
            gtk_combo_box_set_active (GTK_COMBO_BOX (encoding), 6); //explicit CP437
            gchar *text = content ();
            g_assert_nonnull (strstr (text, "╔═══╗")); g_free (text);
            font_is ("DejaVu Sans Mono", NULL); //override must respect the filter
            g_assert_cmpint (gtk_text_view_get_wrap_mode (GTK_TEXT_VIEW (view)), ==, GTK_WRAP_WORD);
            gtk_combo_box_set_active (GTK_COMBO_BOX (encoding), 0);
            font_is ("DejaVu Sans Mono", NULL);
            close_viewer ();
            e2_option_str_set_direct (e2_option_get ("dialog-view-ascii-art-extensions"), " ; *.TXT; *.bin; ");
            open_viewer ("art.txt");
            break;
        }
        case 22:
            font_is ("PxPlus IBM VGA 8x16", "IBM_VGA_8x16.ttf");
            close_viewer ();
            e2_option_str_set_direct (e2_option_get ("dialog-view-ascii-art-extensions"), "");
            open_viewer ("pc.NFO");
            break;
        case 23:
            font_is ("DejaVu Sans Mono", NULL);
            close_viewer ();
            e2_option_sel_set ("dialog-view-ascii-art-scope", 0);
            open_viewer ("untyped");
            break;
        case 24:
            font_is ("PxPlus IBM VGA 8x16", "IBM_VGA_8x16.ttf");
            close_viewer ();
            e2_option_bool_set ("dialog-view-ascii-art", FALSE);
            open_viewer ("pc.NFO");
            break;
        case 25:
            font_is ("DejaVu Sans Mono", NULL);
            close_viewer ();
            e2_option_int_set ("dialog-view-width", 100);
            e2_option_int_set ("dialog-view-max-width", 80);
            e2_option_int_set ("dialog-view-height", 20);
            e2_option_bool_set ("dialog-view-line-numbers", TRUE);
            e2_option_bool_set ("dialog-view-wrap", FALSE);
            open_viewer ("80-columns-100-lines.txt");
            break;
        case 26:
            numbered_width = check_opening_width (FALSE);
            numbered_gutter = gtk_text_view_get_border_window_size (GTK_TEXT_VIEW (view), GTK_TEXT_WINDOW_LEFT);
            capture ("80-columns-numbered.png");
            close_viewer ();
            e2_option_bool_set ("dialog-view-line-numbers", FALSE);
            open_viewer ("80-columns-100-lines.txt");
            break;
        case 27:
            g_assert_cmpint (numbered_width - check_opening_width (FALSE), ==, numbered_gutter);
            close_viewer ();
            e2_option_bool_set ("dialog-view-line-numbers", TRUE);
            open_viewer ("80-columns-1000-lines.txt");
            break;
        case 28:
            g_assert_cmpint (check_opening_width (FALSE) - numbered_width, ==, character_width ());
            close_viewer ();
            e2_option_int_set ("dialog-view-width", 80);
            e2_option_int_set ("dialog-view-max-width", 100);
            open_viewer ("120-columns-100-lines.txt");
            break;
        case 29:
            g_assert_cmpint (check_opening_width (TRUE), ==, numbered_width);
            gtk_button_clicked (GTK_BUTTON (gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), E2_RESPONSE_USER4)));
            wait_until = g_get_monotonic_time () + 5000000;
            break;
        case 30:
        {
            GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
            GtkTextIter cursor;
            gtk_text_buffer_get_iter_at_mark (buffer, &cursor, gtk_text_buffer_get_insert (buffer));
            g_assert_true (gtk_text_iter_is_end (&cursor));
            GtkWidget *scroll = gtk_widget_get_ancestor (view, GTK_TYPE_SCROLLED_WINDOW);
            GtkAdjustment *vertical = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (scroll));
            g_assert_cmpfloat (gtk_adjustment_get_value (vertical), >, 0);
            /* GTK3 animates scrolling; wait for the viewport to reach the end. */
            if (ABS (gtk_adjustment_get_value (vertical) + gtk_adjustment_get_page_size (vertical)
                - gtk_adjustment_get_upper (vertical)) > 1)
            { g_assert_cmpint (g_get_monotonic_time (), <, wait_until); goto wait; }
            close_viewer_event (GDK_DELETE);
            open_position_case ();
            break;
        }
        case 31:
        {
            if (!position_ready (opening_cases[opening_case].at_end)) goto wait;
            if (!refreshed)
            {
                if (opening_case == 3 && !positioned)
                {
                    /* With automatic end positioning disabled, refresh must
                     * preserve a reading position partway through the file. */
                    GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
                    GtkTextIter cursor;
                    GdkRectangle location;
                    gtk_text_buffer_get_iter_at_line (buffer, &cursor, 50);
                    gtk_text_view_get_iter_location (GTK_TEXT_VIEW (view), &cursor, &location);
                    GtkWidget *scroll = gtk_widget_get_ancestor (view, GTK_TYPE_SCROLLED_WINDOW);
                    GtkAdjustment *vertical = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (scroll));
                    /* GTK measures the text in the background, the line can't
                     * be reached before that's done. */
                    if (gtk_adjustment_get_upper (vertical) - gtk_adjustment_get_page_size (vertical) < location.y)
                    { g_assert_cmpint (g_get_monotonic_time (), <, wait_until); goto wait; }
                    gtk_text_buffer_place_cursor (buffer, &cursor);
                    gtk_adjustment_set_value (vertical, location.y);
                    positioned = TRUE;
                    wait_until = g_get_monotonic_time () + 5000000;
                    goto wait;
                }
                gchar *path = g_build_filename (root, opening_cases[opening_case].file, NULL);
                gchar *before;
                g_assert_true (g_file_get_contents (path, &before, NULL, NULL));
                gchar *after = g_strconcat (before, "\nReloaded from disk\n", NULL);
                g_assert_true (g_file_set_contents (path, after, -1, NULL));
                g_free (after); g_free (before); g_free (path);
                /* A user-selected encoding must survive the reload. */
                if (opening_cases[opening_case].at_end)
                    gtk_combo_box_set_active (GTK_COMBO_BOX (find (dialog, "file-viewer-encoding")), 6);
                GtkWidget *original = view;
                gtk_button_clicked (GTK_BUTTON (gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), E2_RESPONSE_REFRESH)));
                g_assert_true (find (dialog, "file-viewer-text") == original);
                refreshed = TRUE;
                wait_until = g_get_monotonic_time () + 5000000;
                goto wait;
            }
            g_assert_cmpint (gtk_combo_box_get_active (GTK_COMBO_BOX (find (dialog, "file-viewer-encoding"))), ==,
                opening_cases[opening_case].at_end ? 6 : 0);
            gchar *text = content ();
            g_assert_true (g_str_has_suffix (text, "\nReloaded from disk\n"));
            if (opening_case == G_N_ELEMENTS (opening_cases) - 1)
            {
                /* A failed read retains the displayed contents; a later refresh
                 * must also handle a file that has been replaced or truncated. */
                gchar *path = g_build_filename (root, opening_cases[opening_case].file, NULL);
                GtkWidget *refresh = gtk_dialog_get_widget_for_response (GTK_DIALOG (dialog), E2_RESPONSE_REFRESH);
                g_assert_cmpint (g_unlink (path), ==, 0);
                gtk_button_clicked (GTK_BUTTON (refresh));
                gchar *retained = content ();
                g_assert_cmpstr (retained, ==, text);
                g_free (retained);
                g_assert_true (g_file_set_contents (path, "truncated\n", -1, NULL));
                gtk_button_clicked (GTK_BUTTON (refresh));
                retained = content ();
                g_assert_cmpstr (retained, ==, "truncated\n");
                g_free (retained); g_free (path);
            }
            g_free (text);
            close_viewer ();
            if (++opening_case < G_N_ELEMENTS (opening_cases))
            { open_position_case (); goto wait; }
            e2_option_bool_set ("dialog-view-open-at-end", FALSE);
            e2_option_str_set_direct (e2_option_get ("dialog-view-open-at-end-extensions"), "*.log");
            e2_config_dialog_create ("file viewer");
            break;
        }
        case 32:
        {
            /* Verify the requested page is usable, not merely registered. */
            GtkWidget *syntax = e2_option_get ("dialog-view-syntax-highlighting")->widget;
            g_assert_true (GTK_IS_TOGGLE_BUTTON (syntax));
            g_assert_true (gtk_widget_get_mapped (syntax));
            g_assert_true (gtk_toggle_button_get_active (GTK_TOGGLE_BUTTON (syntax)));
            GtkWidget *limit = e2_option_get ("dialog-view-size-limit")->widget;
            g_assert_true (GTK_IS_SPIN_BUTTON (limit));
            g_assert_true (gtk_widget_get_mapped (limit));
            g_assert_cmpint (gtk_spin_button_get_value_as_int (GTK_SPIN_BUTTON (limit)), ==, 128);
            gtk_spin_button_set_value (GTK_SPIN_BUTTON (limit), 64);
            E2_OptionSet *width = e2_option_get ("dialog-view-max-width");
            g_assert_true (GTK_IS_SPIN_BUTTON (width->widget));
            g_assert_true (gtk_widget_get_mapped (width->widget));
            GtkWidget *detect = e2_option_get ("dialog-view-ascii-art")->widget;
            GtkWidget *scope = e2_option_get ("dialog-view-ascii-art-scope")->widget;
            GtkWidget *extensions = e2_option_get ("dialog-view-ascii-art-extensions")->widget;
            g_assert_true (GTK_IS_COMBO_BOX (scope));
            g_assert_true (GTK_IS_ENTRY (extensions));
            g_assert_true (gtk_widget_get_mapped (scope));
            g_assert_true (gtk_widget_get_mapped (extensions));
            g_assert_false (gtk_widget_get_sensitive (scope));
            g_assert_false (gtk_widget_get_sensitive (extensions));
            gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (detect), TRUE);
            g_assert_true (gtk_widget_get_sensitive (scope));
            g_assert_true (gtk_widget_get_sensitive (extensions));
            GtkWidget *open_at_end = e2_option_get ("dialog-view-open-at-end")->widget;
            GtkWidget *end_patterns = e2_option_get ("dialog-view-open-at-end-extensions")->widget;
            g_assert_true (GTK_IS_TOGGLE_BUTTON (open_at_end));
            g_assert_true (GTK_IS_ENTRY (end_patterns));
            g_assert_true (gtk_widget_get_mapped (open_at_end));
            g_assert_true (gtk_widget_get_mapped (end_patterns));
            g_assert_cmpstr (gtk_entry_get_text (GTK_ENTRY (end_patterns)), ==, "*.log");
            g_assert_false (gtk_widget_get_sensitive (end_patterns));
            gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (open_at_end), TRUE);
            g_assert_true (gtk_widget_get_sensitive (end_patterns));
            gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (open_at_end), FALSE);
            g_assert_false (gtk_widget_get_sensitive (end_patterns));
            dialog = gtk_widget_get_toplevel (width->widget);
            capture ("settings.png");
            gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (syntax), FALSE);
            gtk_dialog_response (GTK_DIALOG (dialog), E2_RESPONSE_APPLY);
            g_assert_false (e2_option_bool_get ("dialog-view-syntax-highlighting"));
            g_assert_cmpint (e2_option_int_get ("dialog-view-size-limit"), ==, 64);
            open_viewer ("syntax.c");
            g_assert_false (syntax_colored ("return"));
            close_viewer ();
            gchar *done = g_build_filename (root, "passed", NULL);
            g_file_set_contents (done, "passed", -1, NULL); g_free (done);
            e2_main_closedown (TRUE, TRUE, TRUE);
            return FALSE;
        }
    }
    fprintf (stderr, "viewer-ui: step %u passed\n", step++);
wait:
    OPENBGL
    return TRUE;
}
__attribute__((constructor)) static void schedule (void)
{ unsetenv ("LD_PRELOAD"); g_timeout_add (150, tick, NULL); }
