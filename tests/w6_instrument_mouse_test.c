/* SPDX-License-Identifier: GPL-3.0-only */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#ifndef G_OS_WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif
#include "serial_frame.h"
static gchar *copied;
static guint copies;
/* Never touch the user's clipboard during the isolated tests. */
static void test_set_text(GdkClipboard *clipboard, const char *text)
{ (void)clipboard; g_free(copied); copied = g_strdup(text); ++copies; }
#define gdk_clipboard_set_text test_set_text
#include "../src/crt_mouse.c"
#undef gdk_clipboard_set_text
static guint64 epoch = 1;
static gboolean crt = TRUE, online = TRUE, is_paused;
static guint pastes;
static GtkWidget *selected_view;
static guint64 generation(GtkWidget *host) { (void)host; return epoch; }
static gboolean enabled(GtkWidget *host) { (void)host; return crt; }
static gboolean connected(GtkWidget *host) { (void)host; return online; }
static GtkWidget *active(GtkWidget *host) { (void)host; return selected_view; }
static gboolean paused(GtkWidget *host) { (void)host; return is_paused; }
static gchar *selected(GtkWidget *host)
{
    (void)host; GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(selected_view)); GtkTextIter a, z;
    return gtk_text_buffer_get_selection_bounds(b, &a, &z) ? gtk_text_buffer_get_text(b, &a, &z, FALSE) : NULL;
}
static GBytes *selection(GtkWidget *host)
{ (void)host; return tio_crt_mouse_selected_bytes(GTK_TEXT_VIEW(selected_view), FALSE); }
static void paste(GtkWidget *host, guint64 gen, const char *text)
{ (void)host; g_assert_cmpuint(gen, ==, epoch); g_assert_cmpstr(text, ==, "literal"); ++pastes; }
static void drain(void) { while (g_main_context_iteration(NULL, FALSE)); }
static void range(GtkTextBuffer *b, gint from, gint to)
{
    GtkTextIter a, z; gtk_text_buffer_get_iter_at_offset(b, &a, from); gtk_text_buffer_get_iter_at_offset(b, &z, to);
    gtk_text_buffer_select_range(b, &a, &z);
}
static void exact_bytes(void)
{
    const guint8 raw[] = {0, 0xFF, 0x41, 0x0A, 0xE4, 0xB8, 0xAD};
    g_autoptr(GBytes) bytes = g_bytes_new_static(raw, sizeof raw);
    g_autofree gchar *hex = tio_crt_mouse_hex(bytes);
    g_assert_cmpstr(hex, ==, "00 FF 41 0A E4 B8 AD");
    g_autoptr(GBytes) empty = g_bytes_new_static("", 0);
    g_autofree gchar *blank = tio_crt_mouse_hex(empty); g_assert_cmpstr(blank, ==, "");
}
static void dual_selection(void)
{
    GtkWidget *view = g_object_ref_sink(gtk_text_view_new());
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    TioSerialFrame frame = {.direction=TIO_FRAME_RX, .first_row=TRUE, .length=4, .data={0, 0xFF, 'A', '\n'}};
    g_autofree gchar *row = tio_serial_frame_format(&frame, TIO_DISPLAY_DUAL, TRUE);
    frame.direction = TIO_FRAME_TX; frame.length = 2; frame.data[0] = 'B'; frame.data[1] = 0;
    g_autofree gchar *second = tio_serial_frame_format(&frame, TIO_DISPLAY_DUAL, TRUE);
    g_autofree gchar *all = g_strconcat(row, second, NULL);
    gtk_text_buffer_set_text(buffer, all, -1); range(buffer, 0, -1);
    g_autoptr(GBytes) bytes = tio_crt_mouse_selected_bytes(GTK_TEXT_VIEW(view), TRUE);
    g_assert_nonnull(bytes); g_autofree gchar *hex = tio_crt_mouse_hex(bytes);
    g_assert_cmpstr(hex, ==, "00 FF 41 0A 42 00");
    guint offset = strstr(row, "00 FF") - row;
    range(buffer, offset + 3, offset + 8);
    g_clear_pointer(&bytes, g_bytes_unref); bytes = tio_crt_mouse_selected_bytes(GTK_TEXT_VIEW(view), TRUE);
    g_autofree gchar *subset = tio_crt_mouse_hex(bytes); g_assert_cmpstr(subset, ==, "FF 41");
    range(buffer, offset + 1, offset + 2);
    g_assert_null(tio_crt_mouse_selected_bytes(GTK_TEXT_VIEW(view), TRUE));
    guint sidebar = strstr(row, " | ") - row + 3;
    range(buffer, sidebar, sidebar + 4);
    g_clear_pointer(&bytes, g_bytes_unref); bytes = tio_crt_mouse_selected_bytes(GTK_TEXT_VIEW(view), TRUE);
    g_autofree gchar *ascii = tio_crt_mouse_hex(bytes); g_assert_cmpstr(ascii, ==, "00 FF 41 0A");
    range(buffer, 0, offset); g_assert_null(tio_crt_mouse_selected_bytes(GTK_TEXT_VIEW(view), TRUE));
    gtk_text_buffer_set_text(buffer, "UTF-8 中", -1); range(buffer, 0, -1);
    g_clear_pointer(&bytes, g_bytes_unref); bytes = tio_crt_mouse_selected_bytes(GTK_TEXT_VIEW(view), FALSE);
    g_autofree gchar *unicode = tio_crt_mouse_hex(bytes); g_assert_cmpstr(unicode, ==, "55 54 46 2D 38 20 E4 B8 AD");
    g_object_unref(view);
}
static void stale_generation(void)
{
    GtkWidget *host = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    Mouse m = {0}; m.a.generation = generation; m.a.connected = connected; m.a.paste = paste;
    Request *r = request_new(&m, host); r->text = g_strdup("literal"); pastes = 0;
    paste_send(r); g_assert_cmpuint(pastes, ==, 1);
    clipboard_changed(NULL, r); paste_send(r); g_assert_cmpuint(pastes, ==, 1);
    r->clipboard_changed = FALSE; online = FALSE; paste_send(r); g_assert_cmpuint(pastes, ==, 1); online = TRUE;
    g_autoptr(GtkWidget) current = request_host(r); g_assert_true(current == host);
    ++epoch; g_assert_null(request_host(r)); paste_send(r); g_assert_cmpuint(pastes, ==, 1);
    g_clear_object(&current); g_object_unref(host); g_assert_null(request_host(r)); request_free(r);
    g_assert_true(paste_valid("literal\nsecond\tline\r"));
    g_assert_false(paste_valid("unsafe\x1b[200~")); g_assert_false(paste_valid("\x14" "b"));
    g_assert_false(paste_valid("\xff"));
}
static void selection_changes(void)
{
    GtkWidget *host = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    GtkWidget *view = g_object_ref_sink(gtk_text_view_new()); selected_view = view;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    gtk_text_buffer_set_text(buffer, "first second first", -1);
    TioCrtMouseAdapter a = {.generation=generation, .enabled=enabled, .text=selected, .active_view=active};
    tio_crt_mouse_attach(view, host, &a); copies = 0; crt = TRUE;
    range(buffer, 0, 5); drain(); g_assert_cmpstr(copied, ==, "first"); g_assert_cmpuint(copies, ==, 1);
    /* Moving the selection through GTK marks is the same path as Shift+Arrow. */
    range(buffer, 0, 6); drain(); g_assert_cmpstr(copied, ==, "first "); g_assert_cmpuint(copies, ==, 2);
    range(buffer, 0, 6); drain(); g_assert_cmpuint(copies, ==, 2);
    range(buffer, 6, 6); drain(); g_assert_cmpuint(copies, ==, 2); g_assert_cmpstr(copied, ==, "first ");
    range(buffer, 6, 12); drain(); g_assert_cmpstr(copied, ==, "second");
    crt = FALSE; range(buffer, 0, 5); drain(); g_assert_cmpstr(copied, ==, "second");
    crt = TRUE; range(buffer, 13, 18); drain(); g_assert_cmpstr(copied, ==, "first");
    guint before = copies;
    gtk_text_buffer_set_text(buffer, "", 0); drain(); g_assert_cmpuint(copies, ==, before);
    gtk_text_buffer_set_text(buffer, "first second first", -1); range(buffer, 13, 18); drain();
    g_assert_cmpuint(copies, ==, before + 1); before = copies;
    GtkTextIter end; gtk_text_buffer_get_end_iter(buffer, &end); gtk_text_buffer_insert(buffer, &end, " appended", -1);
    drain(); g_assert_cmpuint(copies, ==, before);
    /* A retained/replaced buffer must not call back into a destroyed Mouse. */
    g_object_ref(buffer); GtkTextBuffer *replacement = gtk_text_buffer_new(NULL);
    gtk_text_view_set_buffer(GTK_TEXT_VIEW(view), replacement); range(buffer, 0, 6); drain();
    g_assert_cmpuint(copies, ==, before); g_object_unref(view);
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(host);
    g_assert_cmpuint(g_list_model_get_n_items(controllers), ==, 0);
    gtk_text_buffer_set_text(buffer, "after view destruction", -1); g_object_unref(buffer);
    g_object_unref(replacement); g_object_unref(host); selected_view = NULL;
}
static const char *vte_selection;
static gchar *vte_text(GtkWidget *host) { (void)host; return g_strdup(vte_selection); }
static void vte_selection_changes(void)
{
    if (!g_signal_lookup("selection-changed", GTK_TYPE_BOX))
        g_signal_new("selection-changed", GTK_TYPE_BOX, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    GtkWidget *host = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    GtkWidget *view = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0)); selected_view = view;
    TioCrtMouseAdapter a = {.generation=generation, .enabled=enabled, .text=vte_text, .active_view=active};
    tio_crt_mouse_attach(view, host, &a); crt = TRUE; copies = 0;
    vte_selection = "repeated text"; g_signal_emit_by_name(view, "selection-changed"); drain();
    g_assert_cmpuint(copies, ==, 1);
    /* VTE has no public selection bounds getter; its actual selection-change
     * signal still denotes moving to another occurrence of identical text. */
    g_signal_emit_by_name(view, "selection-changed"); drain(); g_assert_cmpuint(copies, ==, 2);
    vte_selection = NULL; g_signal_emit_by_name(view, "selection-changed"); drain();
    g_assert_cmpuint(copies, ==, 2); g_assert_cmpstr(copied, ==, "repeated text");
    vte_selection = "repeated text"; g_signal_emit_by_name(view, "selection-changed"); drain();
    g_assert_cmpuint(copies, ==, 3);
    g_object_unref(view); g_object_unref(host); selected_view = NULL;
}
static void exact_menu(void)
{
    g_assert_true(context_click(FALSE, 0)); g_assert_false(context_click(TRUE, 0));
    g_assert_true(context_click(TRUE, GDK_SHIFT_MASK)); g_assert_true(context_click(FALSE, GDK_SHIFT_MASK));
    GtkWidget *host = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    GtkWidget *view = g_object_ref_sink(gtk_text_view_new()); selected_view = view;
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)), "copy", -1);
    range(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)), 0, -1);
    TioCrtMouseAdapter a = {.generation=generation, .enabled=enabled, .text=selected, .selection=selection,
        .connected=connected, .paused=paused, .active_view=active};
    tio_crt_mouse_attach(view, host, &a); Mouse *m = g_object_get_data(G_OBJECT(view), "crt-mouse");
    is_paused = FALSE;
    const char *labels[] = {"Copy", "Copy as HEX", "Paste", "Save selection to log snippet…", "Pause display", "Clear terminal"};
    GtkWidget *box = g_object_ref_sink(menu(m, host)); guint i = 0;
    for (GtkWidget *b = gtk_widget_get_first_child(box); b; b = gtk_widget_get_next_sibling(b), ++i) {
        g_assert_cmpuint(i, <, G_N_ELEMENTS(labels)); g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(b)), ==, labels[i]);
    }
    g_assert_cmpuint(i, ==, 6); g_object_unref(box); is_paused = TRUE;
    box = g_object_ref_sink(menu(m, host)); GtkWidget *b = gtk_widget_get_first_child(box);
    for (i = 0; i < 4; ++i) b = gtk_widget_get_next_sibling(b);
    g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(b)), ==, "Resume display");
    g_object_unref(box); g_object_unref(view); g_object_unref(host); drain(); selected_view = NULL;
}
static void snippet_files(void)
{
    const char *work = g_getenv("TIO_INSTRUMENT_TEST_WORK");
    if (!work) { g_test_skip("Set TIO_INSTRUMENT_TEST_WORK to isolated work directory"); return; }
    g_autofree gchar *dir = g_build_filename(work, "mouse-files-XXXXXX", NULL); g_assert_nonnull(g_mkdtemp(dir));
    g_autofree gchar *path = g_build_filename(dir, "snippet.txt", NULL);
    Request r = {0}; r.file = g_file_new_for_path(path); r.bytes = g_bytes_new_static("immutable\n", 10);
    g_autoptr(GError) error = NULL; g_assert_true(snippet_write(&r, &error)); g_assert_no_error(error);
    g_autofree gchar *contents = NULL; g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
    g_assert_cmpstr(contents, ==, "immutable\n");
    /* Creation cannot silently overwrite a file that appeared after choosing. */
    g_assert_false(snippet_write(&r, &error)); g_assert_error(error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG); g_clear_error(&error);
    r.original = snippet_info(r.file, &error); g_assert_no_error(error); g_assert_nonnull(r.original);
    g_clear_pointer(&r.bytes, g_bytes_unref); r.bytes = g_bytes_new_static("confirmed overwrite", 19);
    g_assert_true(snippet_write(&r, &error)); g_assert_no_error(error);
    /* An overwrite confirmation applies to one observed version only. */
    g_assert_false(snippet_write(&r, &error)); g_assert_error(error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG); g_clear_error(&error);
    g_clear_object(&r.original); g_assert_cmpint(g_unlink(path), ==, 0);
#ifndef G_OS_WIN32
    g_autofree gchar *target = g_build_filename(dir, "protected", NULL); g_assert_true(g_file_set_contents(target, "keep", -1, NULL));
    g_assert_cmpint(symlink(target, path), ==, 0);
    g_assert_false(snippet_write(&r, &error)); g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_REGULAR_FILE); g_clear_error(&error);
    g_assert_cmpint(g_unlink(path), ==, 0); g_assert_cmpint(mkfifo(path, 0600), ==, 0);
    gint64 start = g_get_monotonic_time(); g_assert_false(snippet_write(&r, &error));
    g_assert_cmpint(g_get_monotonic_time() - start, <, G_TIME_SPAN_SECOND);
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_REGULAR_FILE); g_clear_error(&error);
    g_clear_pointer(&contents, g_free); g_assert_true(g_file_get_contents(target, &contents, NULL, NULL));
    g_assert_cmpstr(contents, ==, "keep"); g_assert_cmpint(g_unlink(target), ==, 0);
    g_assert_cmpint(g_unlink(path), ==, 0);
#else
    g_assert_cmpint(g_unlink(path), ==, 0);
#endif
    g_object_unref(r.file); g_bytes_unref(r.bytes); g_assert_cmpint(g_rmdir(dir), ==, 0);
}
static TioCrtLinesState hardware;
static guint line_calls, last_line;
static gboolean last_high;
static TioCrtLinesState hardware_state(GtkWidget *host) { (void)host; return hardware; }
static void hardware_command(GtkWidget *host, guint line, gboolean high)
{ (void)host; ++line_calls; last_line = line; last_high = high; }
static void hardware_keys(void)
{
    GtkWidget *host = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    GtkWidget *view = g_object_ref_sink(gtk_text_view_new());
    TioCrtLinesAdapter a = {.state=hardware_state, .command=hardware_command};
    hardware = (TioCrtLinesState){.supported=1, .connected=TRUE}; line_calls = 0;
    GtkWidget *row = g_object_ref_sink(tio_crt_lines_new(host, &a));
    tio_crt_lines_keys(view, row);
    g_autoptr(GListModel) list = gtk_widget_observe_controllers(view);
    g_autoptr(GObject) controller = NULL;
    for (guint i = 0; i < g_list_model_get_n_items(list); ++i) {
        g_autoptr(GObject) object = g_list_model_get_item(list, i);
        if (GTK_IS_EVENT_CONTROLLER_KEY(object)) { controller = g_steal_pointer(&object); break; }
    }
    g_assert_nonnull(controller); gboolean handled = FALSE;
    g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_F7, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, &handled);
    g_assert_true(handled); g_assert_cmpuint(line_calls, ==, 1); g_assert_cmpuint(last_line, ==, 0); g_assert_true(last_high);
    hardware.high = 1;
    g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_F7, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, &handled);
    g_assert_cmpuint(line_calls, ==, 2); g_assert_false(last_high);
    g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_F8, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, &handled);
    g_assert_cmpuint(line_calls, ==, 2); /* RTS unknown/masked */
    hardware.busy = TRUE;
    g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_F9, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, &handled);
    g_assert_cmpuint(line_calls, ==, 2);
    hardware.busy = FALSE;
    g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_F9, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, &handled);
    g_assert_cmpuint(line_calls, ==, 3); g_assert_cmpuint(last_line, ==, 2);
    g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_F9, 0, GDK_CONTROL_MASK, &handled);
    g_assert_false(handled); g_assert_cmpuint(line_calls, ==, 3);
    g_object_unref(host);
    g_signal_emit_by_name(controller, "key-pressed", GDK_KEY_F9, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, &handled);
    g_assert_cmpuint(line_calls, ==, 3); /* controller/row outlive closed host */
    g_object_unref(row); g_object_unref(view);
}
static void tio_readback(void)
{
    guint high = 99;
    const char *valid = "[12:01] Line states:\n[12:01]  DTR: HIGH\n[12:01]  RTS: LOW\n[12:01]  CTS: HIGH\n[12:01]  DSR: LOW\n[12:01]  DCD: HIGH\n[12:01]  RI : LOW\n";
    g_assert_true(tio_crt_lines_parse_tio(valid, &high)); g_assert_cmpuint(high, ==, 21);
    g_assert_false(tio_crt_lines_parse_tio("Line states:\n DTR: HIGH\n", &high));
    g_assert_false(tio_crt_lines_parse_tio("Could not get line state (unsupported)", &high));
    g_autofree gchar *partial = g_strconcat(valid, "Line states:\n DTR: LOW\n", NULL);
    g_assert_false(tio_crt_lines_parse_tio(partial, &high));
    g_autofree gchar *invalid = g_strdup(valid); *strstr(invalid, "LOW") = 'X';
    g_assert_false(tio_crt_lines_parse_tio(invalid, &high));
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (!gtk_init_check()) return 77;
    g_test_add_func("/w6/instrument/hex-exact-bytes", exact_bytes);
    g_test_add_func("/w6/instrument/raw-dual-selection", dual_selection);
    g_test_add_func("/w6/instrument/stale-generation-clipboard-and-closed-tab", stale_generation);
    g_test_add_func("/w6/instrument/selection-changes", selection_changes);
    g_test_add_func("/w6/instrument/vte-selection-signals", vte_selection_changes);
    g_test_add_func("/w6/instrument/exact-menu-and-shift", exact_menu);
    g_test_add_func("/w6/instrument/snippet-safe-files", snippet_files);
    g_test_add_func("/w6/instrument/tio-readback-parser", tio_readback);
    g_test_add_func("/w6/instrument/hardware-keys-and-lifetime", hardware_keys);
    int result = g_test_run(); g_free(copied); return result;
}
