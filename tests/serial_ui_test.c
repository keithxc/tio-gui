/* SPDX-License-Identifier: GPL-3.0-only */
#define _XOPEN_SOURCE 600
#define _DEFAULT_SOURCE
#include "native_console_private.h"
#include "serial_tools.h"
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include "native_ui_wait.h"
static void spin(guint milliseconds)
{
    gint64 end = g_get_monotonic_time() + milliseconds * 1000;
    while (g_get_monotonic_time() < end) { while (g_get_monotonic_time() < end && g_main_context_iteration(NULL, FALSE)) {} g_usleep(1000); }
}
static GtkWidget *dialog_button(GtkWidget *widget, const gchar *label)
{
    if (GTK_IS_BUTTON(widget) && !g_strcmp0(gtk_button_get_label(GTK_BUTTON(widget)), label)) return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *button = dialog_button(child, label); if (button) return button;
    }
    return NULL;
}
static void confirm_dialog(GtkWindow *parent, const gchar *label)
{
    spin(100); GListModel *windows = gtk_window_get_toplevels();
    g_autoptr(GtkWidget) button = NULL;
    for (guint i = 0; i < g_list_model_get_n_items(windows); i++) {
        g_autoptr(GtkWindow) window = g_list_model_get_item(windows, i);
        if (gtk_window_get_transient_for(window) != parent) continue;
        GtkWidget *found = dialog_button(GTK_WIDGET(window), label);
        if (found) { button = g_object_ref(found); break; }
    }
    g_assert_nonnull(button); g_signal_emit_by_name(button, "clicked"); spin(100);
}
static void save_layout(GtkWindow *window, const char *name)
{
    const char *directory = g_getenv("TIO_TEST_LAYOUT_DIR"); if (!directory) return;
    spin(300);
    g_autoptr(GdkPaintable) paintable = gtk_widget_paintable_new(GTK_WIDGET(window));
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), gtk_widget_get_width(GTK_WIDGET(window)), gtk_widget_get_height(GTK_WIDGET(window)));
    g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
    g_autoptr(GdkTexture) texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, NULL);
    g_autofree gchar *path = g_build_filename(directory, name, NULL); g_assert_true(gdk_texture_save_to_png(texture, path));
}
static void log_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; gboolean *done = data;
    g_assert_true(tio_log_finish(result, NULL)); *done = TRUE;
}
static void log_rejected_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; gboolean *done = data; g_autoptr(GError) error = NULL;
    g_assert_false(tio_log_finish(result, &error)); g_assert_error(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK); *done = TRUE;
}
static void wait_log_done(gboolean *done)
{
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (!*done && g_get_monotonic_time() < deadline) spin(5);
    g_assert_true(*done); spin(10);
}
static void check_log_descriptor(const char *path)
{
    TioLogWriter *log = tio_log_open(path, NULL); g_assert_nonnull(log);
    g_autoptr(GBytes) premature = g_bytes_new_static("not connected", 13);
    g_assert_false(tio_log_enqueue(log, premature)); g_assert_false(tio_log_failed(log));
    int fd = tio_log_dup_fd(log, NULL); g_assert_cmpint(fd, >=, 3);
    g_assert_cmpint(fcntl(fd, F_GETFD) & FD_CLOEXEC, !=, 0);
    g_assert_cmpint(fcntl(fd, F_GETFL) & O_APPEND, !=, 0);
    struct stat pinned, named;
    g_assert_cmpint(fstat(fd, &pinned), ==, 0); g_assert_cmpint(stat(path, &named), ==, 0);
    g_assert_true(pinned.st_dev == named.st_dev && pinned.st_ino == named.st_ino);
    g_assert_cmpint(close(fd), ==, 0); tio_log_unref(log);
    g_autofree gchar *contents = NULL;
    g_assert_true(g_file_get_contents(path, &contents, NULL, NULL)); g_assert_cmpstr(contents, ==, "keep");
#ifdef __linux__
    /* The pinned tio 3.9 opens its --log-file with a+ or w+. Exercise the
     * ordinary append flow using the same proc-fd form passed to the child. */
    log = tio_log_open(path, NULL); g_assert_nonnull(log);
    fd = tio_log_dup_fd(log, NULL); g_assert_cmpint(fd, >=, 3);
    g_autofree gchar *fd_path = g_strdup_printf("/proc/self/fd/%d", fd);
    FILE *stream = fopen(fd_path, "a+"); g_assert_nonnull(stream);
    g_assert_cmpint(fputs(" child", stream), >=, 0); g_assert_cmpint(fclose(stream), ==, 0);
    g_assert_cmpint(close(fd), ==, 0); tio_log_unref(log);
    g_clear_pointer(&contents, g_free);
    g_assert_true(g_file_get_contents(path, &contents, NULL, NULL)); g_assert_cmpstr(contents, ==, "keep child");
    g_assert_true(g_file_set_contents(path, "keep", 4, NULL));
#endif
}
static void check_log_io(const char *directory)
{
    g_autofree gchar *path = g_build_filename(directory, "ordered.log", NULL);
    g_autofree gchar *alias = g_build_filename(directory, "ordered-alias.log", NULL);
    g_assert_true(g_file_set_contents(path, "keep", 4, NULL));
    check_log_descriptor(path);
    TioLogWriter *log = tio_log_open(path, NULL); g_assert_nonnull(log);
    /* Opening and abandoning a reservation must preserve the existing log. */
    tio_log_unref(log);
    g_autofree gchar *contents = NULL;
    g_assert_true(g_file_get_contents(path, &contents, NULL, NULL)); g_assert_cmpstr(contents, ==, "keep");
    log = tio_log_open(path, NULL); g_assert_nonnull(log);
    g_assert_cmpint(link(path, alias), ==, 0);
    g_autoptr(GError) error = NULL;
    g_assert_null(tio_log_open(alias, &error)); g_assert_error(error, G_IO_ERROR, G_IO_ERROR_BUSY);
    int append_fd = tio_log_dup_fd(log, NULL); g_assert_cmpint(append_fd, >=, 3);
    gboolean done = FALSE; tio_log_start(log, TRUE, log_done, &done);
    g_clear_error(&error);
    g_assert_cmpint(tio_log_dup_fd(log, &error), ==, -1); g_assert_error(error, G_IO_ERROR, G_IO_ERROR_BUSY);
    g_autoptr(GBytes) first = g_bytes_new_static(" first", 6), second = g_bytes_new_static(" second", 7);
    g_assert_true(tio_log_enqueue(log, first));
    /* A shared descriptor's offset may change; O_APPEND must still place each
     * write at EOF rather than relying on a one-time seek in the writer. */
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    struct stat info;
    do { spin(5); g_assert_cmpint(fstat(append_fd, &info), ==, 0); }
    while (info.st_size != 10 && g_get_monotonic_time() < deadline);
    g_assert_cmpint(info.st_size, ==, 10);
    g_assert_cmpint(lseek(append_fd, 0, SEEK_SET), ==, 0);
    g_assert_true(tio_log_enqueue(log, second));
    g_assert_cmpint(close(append_fd), ==, 0);
    tio_log_close(log); tio_log_unref(log); wait_log_done(&done);
    g_clear_pointer(&contents, g_free);
    g_assert_true(g_file_get_contents(path, &contents, NULL, NULL)); g_assert_cmpstr(contents, ==, "keep first second");
    log = tio_log_open(alias, NULL); g_assert_nonnull(log); tio_log_unref(log);
    g_assert_cmpint(unlink(alias), ==, 0);
    /* Many small inputs share the bounded pending buffer. Overflow rejects
     * further input, preserves their order and drains all accepted bytes. */
    log = tio_log_open(path, NULL); g_assert_nonnull(log); done = FALSE;
    tio_log_start(log, TRUE, log_rejected_done, &done);
    g_autoptr(GBytes) accepted = g_bytes_new_take(g_malloc0(4096), 4096);
    for (guint i = 0; i < 256; ++i) g_assert_true(tio_log_enqueue(log, accepted));
    g_autoptr(GBytes) oversized = g_bytes_new_take(g_malloc0(4 * 1024 * 1024 + 1), 4 * 1024 * 1024 + 1);
    g_assert_false(tio_log_enqueue(log, oversized)); g_assert_true(tio_log_failed(log));
    g_assert_false(tio_log_enqueue(log, first));
    tio_log_close(log); tio_log_unref(log); wait_log_done(&done);
    g_clear_pointer(&contents, g_free); gsize length = 0;
    g_assert_true(g_file_get_contents(path, &contents, &length, NULL));
    g_assert_cmpuint(length, ==, 17 + 256 * 4096);
    g_assert_cmpmem(contents, 17, "keep first second", 17);
    for (gsize i = 17; i < length; ++i) g_assert_cmpint(contents[i], ==, 0);
    /* Truncation is deferred until start, then a normal non-append session
     * replaces the old contents and finishes successfully. */
    log = tio_log_open(path, NULL); g_assert_nonnull(log); done = FALSE;
    tio_log_start(log, FALSE, log_done, &done);
    g_assert_true(tio_log_enqueue(log, first));
    tio_log_close(log); tio_log_unref(log); wait_log_done(&done);
    g_clear_pointer(&contents, g_free);
    g_assert_true(g_file_get_contents(path, &contents, NULL, NULL)); g_assert_cmpstr(contents, ==, " first");
    g_assert_cmpint(unlink(path), ==, 0);
}
static void check_overflow_close(App *app, Tab *tab, const char *directory)
{
    g_autofree gchar *log = g_build_filename(directory, "overflow.log", NULL);
    tio_native_console_text(tab->log_path, log);
    gtk_check_button_set_active(tab->logging, TRUE);
    g_signal_emit_by_name(tab->connect, "clicked");
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (!tab->connected && g_get_monotonic_time() < deadline) spin(5);
    g_assert_true(tab->connected);
    g_assert_nonnull(tab->log);

    g_autoptr(GBytes) excess = g_bytes_new_take(g_malloc0(4 * 1024 * 1024 + 1), 4 * 1024 * 1024 + 1);
    g_assert_false(tio_log_enqueue(tab->log, excess));
    tio_native_console_tick(tab);
    g_assert_null(tab->serial);
    g_assert_true(tab->log_closing);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (tab->log_closing && g_get_monotonic_time() < deadline) spin(5);
    g_assert_false(tab->log_closing);
    g_assert_true(tab->log_error);
    g_assert_cmpstr(gtk_label_get_text(tab->status), ==, "日志队列已满，已丢弃 4194305 字节的日志。");

    g_autoptr(GtkWidget) page = g_object_ref(tab->page);
    tio_native_console_remove_tab(tab);
    g_assert_cmpuint(app->tabs->len, ==, 2);
    g_assert_nonnull(g_object_get_data(G_OBJECT(page), "close-log-error-pending"));
    confirm_dialog(app->window, _("Close"));
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (app->tabs->len > 1 && g_get_monotonic_time() < deadline) spin(5);
    g_assert_cmpuint(app->tabs->len, ==, 1);
    g_assert_null(g_object_get_data(G_OBJECT(page), "tab"));
    g_assert_cmpint(unlink(log), ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL); gtk_init();
    int master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    g_assert_cmpint(master, >=, 0); g_assert_cmpint(grantpt(master), ==, 0); g_assert_cmpint(unlockpt(master), ==, 0);
    g_autofree gchar *name = g_strdup(ptsname(master));
    g_autofree gchar *directory = g_dir_make_tmp("tio-ui-XXXXXX", NULL);
    check_log_io(directory);
    App app = {0}; app.tabs = g_ptr_array_new(); tio_settings_init(&app.settings);
    tio_native_console_replace(&app.settings.language, "zh_CN");
    app.settings_path = g_build_filename(directory, "serial.ini", NULL);
    app.application = gtk_application_new("io.github.keithxc.tio_gui.serial.test", G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app.application), NULL, NULL));
    g_test_message("activate");
    tio_native_console_activate(app.application, &app); wait_window_drawn(app.window); Tab *tab = g_ptr_array_index(app.tabs, 0);
    g_assert_cmpstr(gtk_button_get_label(tab->connect), ==, "连接");
    /* Window dragging must stay strictly inside empty top header space, never
       wrapping the console/data area where text selection happens. */
    GtkWidget *header = tio_chrome_find_header(GTK_WIDGET(app.notebook));
    g_assert_nonnull(header);
    g_assert_nonnull(g_object_get_data(G_OBJECT(header), "tio-header-drag"));
    for (GtkWidget *w = GTK_WIDGET(tab->view); w != NULL; w = gtk_widget_get_parent(w))
        g_assert_false(GTK_IS_WINDOW_HANDLE(w));
    g_assert_false(gtk_widget_is_ancestor(GTK_WIDGET(tab->view), header));
    g_assert_false(gtk_widget_is_ancestor(tab->page, header));
    int header_w = gtk_widget_get_width(header), header_h = gtk_widget_get_height(header);
    g_assert_cmpint(header_w, >, 100);
    g_assert_cmpint(header_h, >, 10);
    gboolean has_drag_space = FALSE;
    for (int x = 1; x < header_w; ++x)
        if (tio_chrome_header_is_empty(header, x, header_h * 0.5)) { has_drag_space = TRUE; break; }
    g_assert_true(has_drag_space);
    graphene_point_t pt;
    g_assert_true(gtk_widget_compute_point(GTK_WIDGET(tab->title), header,
        &GRAPHENE_POINT_INIT(8.0f, 4.0f), &pt));
    g_assert_false(tio_chrome_header_is_empty(header, pt.x, pt.y));
    GtkWidget *action_box = gtk_notebook_get_action_widget(app.notebook, GTK_PACK_START);
    for (GtkWidget *c = gtk_widget_get_first_child(action_box); c; c = gtk_widget_get_next_sibling(c)) {
        if (GTK_IS_BUTTON(c) || GTK_IS_MENU_BUTTON(c) || gtk_widget_has_css_class(c, "tio-traffic-lights")) {
            g_assert_true(gtk_widget_compute_point(c, header,
                &GRAPHENE_POINT_INIT(gtk_widget_get_width(c) * 0.5f, gtk_widget_get_height(c) * 0.5f), &pt));
            g_assert_false(tio_chrome_header_is_empty(header, pt.x, pt.y));
        }
    }
    g_assert_true(gtk_widget_compute_point(GTK_WIDGET(tab->view), header,
        &GRAPHENE_POINT_INIT(20.0f, 20.0f), &pt));
    g_assert_cmpfloat(pt.y, >=, (float)header_h);
    g_assert_false(tio_chrome_header_is_empty(header, pt.x, pt.y));
    save_layout(app.window, "native-main.png");
    tio_native_console_quick_edit(NULL, tab); wait_window_drawn(tab->quick_window); save_layout(tab->quick_window, "native-quick.png");
    gtk_widget_set_visible(GTK_WIDGET(tab->quick_window), FALSE); spin(300);
    g_assert_false(gtk_widget_get_visible(tab->search_row));
    tio_native_console_show_search(NULL, tab); g_assert_true(gtk_widget_get_visible(tab->search_row));
    tio_native_console_search_key(NULL, GDK_KEY_Escape, 0, 0, tab);
    g_assert_false(gtk_widget_get_visible(tab->search_row));
    /* Appearance changes are global and must preserve live controls and config. */
    gtk_drop_down_set_selected(app.theme, 2);
    gboolean dark = FALSE;
    g_object_get(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", &dark, NULL);
    g_assert_true(dark);
    gtk_drop_down_set_selected(app.theme, 1);
    g_object_get(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", &dark, NULL);
    g_assert_false(dark);
    gtk_drop_down_set_selected(app.theme, 0);
#ifdef __APPLE__
    /* Exercise the actual macOS preference without changing the user's theme. */
    gboolean system_dark = tio_native_console_macos_system_dark();
    g_test_message("macOS system dark preference: %s", system_dark ? "yes" : "no");
    g_object_get(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", &dark, NULL);
    g_assert_cmpint(dark, ==, system_dark);
    g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", !system_dark, NULL);
    spin(2200); /* The running application's timer must restore system appearance. */
    g_object_get(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", &dark, NULL);
    g_assert_cmpint(dark, ==, system_dark);
    gtk_drop_down_set_selected(app.theme, system_dark ? 1 : 2);
    tio_native_console_poll_system_theme(&app);
    g_object_get(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", &dark, NULL);
    g_assert_cmpint(dark, ==, !system_dark); /* An explicit choice stays explicit. */
    gtk_drop_down_set_selected(app.theme, 0);
#endif
    g_test_message("language");
    gtk_drop_down_set_selected(app.language, 1);
    TioSettings prefs; tio_settings_init(&prefs);
    g_assert_true(tio_settings_load_from_store(&prefs, app.settings_path, NULL));
    g_assert_cmpstr(prefs.theme, ==, "system"); g_assert_cmpstr(prefs.language, ==, "en");
    tio_settings_clear(&prefs);
    g_assert_cmpstr(gtk_button_get_label(tab->connect), ==, "Connect");
    GtkWidget *connection = gtk_stack_get_child_by_name(tab->settings_stack, "connection");
    GtkStackPage *page = gtk_stack_get_page(tab->settings_stack, connection);
    g_assert_cmpstr(gtk_stack_page_get_title(page), ==, "Connection");
    g_assert_cmpstr(gtk_button_get_label(tab->quick.customize), ==, "Customize…");
    gtk_drop_down_set_selected(app.language, native_language_index("zh_TW"));
    g_assert_cmpstr(gtk_button_get_label(tab->connect), ==, "連線");
    g_assert_cmpstr(gtk_stack_page_get_title(page), ==, "連線");
    gtk_drop_down_set_selected(app.language, native_language_index("en"));
    g_assert_cmpstr(gtk_stack_page_get_title(page), ==, "Connection");
    gtk_drop_down_set_selected(app.language, 0);
    g_assert_cmpstr(gtk_button_get_label(tab->connect), ==, "连接");
    g_test_message("connect");
    tio_native_console_text(tab->device, name); gtk_check_button_set_active(tab->reconnect, FALSE);
    g_autofree gchar *log = g_build_filename(directory, "bytes.log", NULL);
    tio_native_console_text(tab->log_path, log); gtk_check_button_set_active(tab->logging, TRUE);
    g_signal_emit_by_name(tab->connect, "clicked");
    for (guint i = 0; i < 100 && !tab->connected; i++) spin(10);
    g_assert_true(tab->connected);
    /* Translate an active workspace without replacing its transport or user data. */
    TioNativeSerial *active = tab->serial;
    tio_native_console_text(tab->send, "语言 / input stays");
    gtk_drop_down_set_selected(app.language, 1);
    g_assert_true(tab->serial == active); g_assert_cmpstr(tio_native_console_entry(tab->send), ==, "语言 / input stays");
    g_assert_cmpstr(tio_native_console_entry(tab->device), ==, name); g_assert_cmpstr(tio_native_console_entry(tab->baud), ==, "115200");
    g_assert_cmpstr(gtk_button_get_label(tab->connect), ==, "Disconnect");
    g_autofree gchar *connected_status = g_strdup_printf("%s — Connected", name);
    g_assert_cmpstr(gtk_label_get_text(tab->status), ==, connected_status);
    gtk_drop_down_set_selected(app.language, 0);
    /* Closing the quick editor discards drafts, even if preferences are saved. */
    g_autofree gchar *original_quick = g_strdup(tab->config.quick_payloads[0]);
    g_test_message("quick editor draft lifecycle");
    tio_native_console_quick_edit(NULL, tab); wait_window_drawn(tab->quick_window); tio_native_console_text(tab->quick_text[0], "discard this draft");
    gtk_widget_set_visible(GTK_WIDGET(tab->quick_window), FALSE); spin(300); g_assert_true(tio_native_console_save(&app, NULL));
    g_assert_cmpstr(tab->config.quick_payloads[0], ==, original_quick);
    tio_native_console_quick_edit(NULL, tab); wait_window_drawn(tab->quick_window); g_assert_cmpstr(tio_native_console_entry(tab->quick_text[0]), ==, original_quick);
    gtk_widget_set_visible(GTK_WIDGET(tab->quick_window), FALSE); spin(300);
    g_assert_false(gtk_widget_get_sensitive(GTK_WIDGET(tab->device)));
    g_assert_true(gtk_widget_get_sensitive(tab->advanced));
    g_test_message("transport");
    const guint8 incoming[] = {'O', 'K', '\r', '\n', 0, 0x11, 0x13, 0x14, 0x80, 0xff};
    g_assert_cmpint(write(master, incoming, sizeof incoming), ==, sizeof incoming);
    for (guint i = 0; i < 100 && tab->rx < sizeof incoming; i++) spin(10);
    g_assert_cmpuint(tab->rx, ==, sizeof incoming);
    gtk_check_button_set_active(tab->hex_tx, TRUE); gtk_drop_down_set_selected(tab->ending, 3);
    guint history_count = app.settings.history->len;
    tio_native_console_text(tab->send, "invalid hex"); tio_native_console_send_clicked(NULL, tab);
    g_assert_cmpuint(app.settings.history->len, ==, history_count);
    tio_native_console_text(tab->send, "00 11 13 14 FF"); g_signal_emit_by_name(tab->send, "activate");
    for (guint i = 0; i < 100 && tab->tx < 7; i++) spin(10);
    guint8 output[32]; ssize_t length = read(master, output, sizeof output);
    const guint8 expected[] = {0, 0x11, 0x13, 0x14, 0xff, '\r', '\n'};
    g_assert_cmpmem(output, length, expected, sizeof expected); g_assert_cmpuint(tab->tx, ==, 7);
    /* Unhandled printable keys and IM commits must reach the serial peer. */
    g_assert_true(tio_native_console_key_pressed(NULL, GDK_KEY_a, 0, 0, tab));
    g_assert_true(tio_native_console_key_pressed(NULL, GDK_KEY_C, 0, GDK_SHIFT_MASK, tab));
    g_assert_true(tio_native_console_key_pressed(NULL, GDK_KEY_c, 0, GDK_CONTROL_MASK, tab));
    tio_native_console_committed(NULL, "中", tab);
    const guint8 typed[] = {'a', 'C', 3, 0xe4, 0xb8, 0xad};
    for (guint i = 0; i < 100 && tab->tx < 7 + sizeof typed; i++) spin(10);
    length = read(master, output, sizeof output);
    g_assert_cmpmem(output, length, typed, sizeof typed);
    /* Logging is independent of presentation and drains on explicit disconnect. */
    gtk_toggle_button_set_active(tab->hex_rx, TRUE);
    const guint64 tail_rx = tab->rx + 4;
    g_assert_cmpint(write(master, "tail", 4), ==, 4);
    const gint64 receive_deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (tab->rx < tail_rx && g_get_monotonic_time() < receive_deadline) spin(5);
    g_assert_cmpuint(tab->rx, ==, tail_rx);
    g_signal_emit_by_name(tab->connect, "clicked"); g_assert_null(tab->serial);
    gint64 close_deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (tab->log_closing && g_get_monotonic_time() < close_deadline) spin(5);
    g_assert_false(tab->log_closing); g_assert_false(tab->log_error);
    g_autofree gchar *logged = NULL; gsize log_length;
    g_assert_true(g_file_get_contents(log, &logged, &log_length, NULL));
    g_assert_cmpuint(log_length, ==, sizeof incoming + 4);
    g_assert_cmpmem(logged, sizeof incoming, incoming, sizeof incoming);
    g_assert_cmpmem(logged + sizeof incoming, 4, "tail", 4);
    tio_native_console_text(tab->profile, "test"); tio_native_console_profile_save(NULL, tab);
    g_assert_nonnull(tio_settings_find_profile(&app.settings, "test"));
    tio_native_console_profile_load(NULL, tab); g_assert_cmpuint(app.tabs->len, ==, 2);
    Tab *second = g_ptr_array_index(app.tabs, 1); g_assert_cmpstr(tio_native_console_entry(second->device), ==, name);
    g_assert_null(second->serial);
    check_overflow_close(&app, second, directory);
    g_test_message("paste belongs to the connection that requested it");
    gtk_check_button_set_active(tab->logging, FALSE);
    tio_native_console_connect_clicked(NULL, tab);
    for (guint i = 0; i < 100 && !tab->connected; i++) spin(10);
    g_assert_true(tab->connected);
    guint64 old_generation = tab->connection_generation;
    tio_native_console_paste_text(tab->page, old_generation, "old\nconfirmation");
    tio_native_console_stop_tab(tab);
    tio_native_console_connect_clicked(NULL, tab);
    for (guint i = 0; i < 100 && !tab->connected; i++) spin(10);
    g_assert_true(tab->connected); g_assert_cmpuint(tab->connection_generation, !=, old_generation);
    confirm_dialog(app.window, _("Paste"));
    tio_native_console_paste_text(tab->page, old_generation, "old");
    spin(50); g_assert_cmpint(read(master, output, sizeof output), <=, 0);
    tio_native_console_paste_text(tab->page, tab->connection_generation, "new\nconfirmation");
    confirm_dialog(app.window, _("Paste"));
    for (guint i = 0; i < 100 && tab->tx < 16; i++) spin(10);
    ssize_t pasted = -1;
    for (guint i = 0; i < 100 && pasted < 0; i++) {
        spin(5); pasted = read(master, output, sizeof output);
    }
    g_assert_cmpmem(output, pasted, "new\nconfirmation", 16);
    tio_native_console_stop_tab(tab);
    g_test_message("failed-open");
    /* Failed opens must preserve an existing non-append log and unlock controls. */
    gtk_check_button_set_active(tab->logging, TRUE);
    gtk_check_button_set_active(tab->log_append, FALSE);
    tio_native_console_text(tab->device, "/nonexistent-tio-ui-port");
    g_signal_emit_by_name(tab->connect, "clicked");
    for (guint i = 0; i < 100 && tab->serial; i++) spin(10);
    g_assert_null(tab->serial); g_assert_false(tab->connected);
    g_autofree gchar *preserved = NULL; gsize preserved_length;
    g_assert_true(g_file_get_contents(log, &preserved, &preserved_length, NULL));
    g_assert_cmpmem(preserved, preserved_length, logged, log_length);
    g_assert_true(gtk_widget_get_sensitive(tab->controls));
    g_assert_true(gtk_widget_get_sensitive(tab->advanced));
    g_assert_cmpstr(gtk_button_get_label(tab->connect), ==, "连接");
    g_assert_nonnull(strstr(gtk_label_get_text(tab->status), "/nonexistent-tio-ui-port"));
    g_test_message("search");
    GtkTextBuffer *search_buffer = gtk_text_view_get_buffer(tab->view);
    gtk_text_buffer_set_text(search_buffer, "中文 ERROR\nerror\nERROR\n", -1);
    gtk_editable_set_text(GTK_EDITABLE(tab->search), "error"); spin(200);
    g_assert_cmpstr(gtk_label_get_text(tab->search_feedback), ==, "1 / 3");
    tio_native_console_search_next(NULL, tab);
    g_assert_cmpstr(gtk_label_get_text(tab->search_feedback), ==, "2 / 3");
    tio_native_console_search_key(NULL, GDK_KEY_Return, 0, GDK_SHIFT_MASK, tab);
    g_assert_cmpstr(gtk_label_get_text(tab->search_feedback), ==, "1 / 3");
    gtk_toggle_button_set_active(tab->search_case, TRUE);
    g_assert_cmpstr(gtk_label_get_text(tab->search_feedback), ==, "1 / 1");
    g_assert_false(tio_native_console_checked(tab->follow));
    gtk_editable_set_text(GTK_EDITABLE(tab->search), "pending");
    tio_native_console_search_key(NULL, GDK_KEY_Escape, 0, 0, tab); spin(300);
    g_assert_false(tab->searching);
    g_assert_cmpstr(gtk_label_get_text(tab->search_feedback), ==, "");
    app.settings.font_size = 18; tio_native_console_font(GTK_WIDGET(tab->view), 18);
    g_assert_true(tio_native_console_save(&app, NULL));
    TioSettings restored; tio_settings_init(&restored);
    g_assert_true(tio_settings_load_from_store(&restored, app.settings_path, NULL));
    g_assert_cmpuint(restored.font_size, ==, 18); tio_settings_clear(&restored);
    g_test_message("quit");
    tio_native_console_quit(&app); spin(30);
    tio_settings_clear(&app.settings); g_object_unref(app.application); g_ptr_array_unref(app.tabs);
    g_autofree gchar *settings_backup = g_strconcat(app.settings_path, ".bk", NULL);
    g_autofree gchar *settings_lock = g_strconcat(app.settings_path, ".lock", NULL);
    unlink(app.settings_path); unlink(settings_backup); unlink(settings_lock);
    g_free(app.settings_path); unlink(log); rmdir(directory); close(master);
    g_print("Serial GUI transport, logging, profiles and lifecycle passed\n"); return 0;
}
