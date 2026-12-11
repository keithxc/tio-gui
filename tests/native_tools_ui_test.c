/* SPDX-License-Identifier: GPL-3.0-only */
#define _XOPEN_SOURCE 600
#define _DEFAULT_SOURCE
#include "native_console_private.h"
#include "serial_tools.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include "modbus.h"
#include "native_ui_wait.h"
typedef struct { GtkScrolledWindow *highlight, *terminal; guint count; } GtkSnapshotQuirk;
static GtkSnapshotQuirk *active_snapshot_quirk;
static GThread *gtk_test_thread;
#ifdef __APPLE__
static GtkWidget *fixture_descendant(GtkWidget *widget, gconstpointer address)
{
    if (!widget) return NULL;
    if (widget == address) return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = fixture_descendant(child, address); if (found) return found;
    }
    return NULL;
}
#endif
static gboolean stress_log_fatal(const gchar *domain, GLogLevelFlags level, const gchar *message, gpointer data)
{
#ifndef __APPLE__
    (void)domain; (void)level; (void)message; (void)data;
    return TRUE;
#else
    GtkSnapshotQuirk *quirk = data;
    if (g_strcmp0(domain, "Gtk") || (level & G_LOG_LEVEL_MASK) != G_LOG_LEVEL_WARNING ||
        gtk_get_major_version() != 4 || gtk_get_minor_version() != 22 || gtk_get_micro_version() != 4) return TRUE;
    void *object = NULL; int end = 0;
    if (!message || sscanf(message, "Trying to snapshot GtkGizmo %p without a current allocation%n", &object, &end) != 1 || !end || message[end]) return TRUE;
    /* The address in a log is only compared, never dereferenced. Resolve it
     * through the owned fixture's actual scrollbar descendants first. */
    GtkWidget *trough = NULL, *bar = NULL;
    GtkScrolledWindow *scrolls[] = {quirk->highlight, quirk->terminal};
    for (guint i = 0; i < G_N_ELEMENTS(scrolls) && !trough; i++) {
        GtkWidget *bars[] = {gtk_scrolled_window_get_vscrollbar(scrolls[i]), gtk_scrolled_window_get_hscrollbar(scrolls[i])};
        for (guint j = 0; j < G_N_ELEMENTS(bars); j++) {
            GtkWidget *found = fixture_descendant(bars[j], object);
            if (found) { trough = found; bar = bars[j]; break; }
        }
    }
    if (!trough || strcmp(G_OBJECT_TYPE_NAME(trough), "GtkGizmo") || strcmp(gtk_widget_get_css_name(trough), "trough") ||
        !gtk_widget_get_mapped(trough) || gtk_widget_get_width(trough) <= 0 || gtk_widget_get_height(trough) <= 0) return TRUE;
    GtkWidget *range = gtk_widget_get_parent(trough);
    if (!GTK_IS_RANGE(range) || strcmp(gtk_widget_get_css_name(range), "range") || gtk_widget_get_parent(range) != bar) return TRUE;
    /* Reproduced with unchanged dc050b3 and this exact GTK runtime: range
     * adjustment updates invalidate its already-allocated internal trough while
     * TextView lazily validates a snapshot. Keep all other diagnostics fatal. */
    ++quirk->count;
    g_printerr("KNOWN GTK 4.22.4 stress warning #%u: %s\n", quirk->count, message);
    return FALSE;
#endif
}
static GLogWriterOutput stress_log_writer(GLogLevelFlags level, const GLogField *fields, gsize count, gpointer data)
{
    (void)data;
    GtkSnapshotQuirk *quirk = g_atomic_pointer_get(&active_snapshot_quirk);
    if (quirk && g_thread_self() == gtk_test_thread && (level & G_LOG_LEVEL_MASK) == G_LOG_LEVEL_WARNING) {
        const char *domain = NULL, *message = NULL;
        for (gsize i = 0; i < count; i++) {
            if (!strcmp(fields[i].key, "GLIB_DOMAIN")) domain = fields[i].value;
            if (!strcmp(fields[i].key, "MESSAGE")) message = fields[i].value;
        }
        /* GTK uses structured logging, which bypasses GTest's legacy fatal
         * callback. Only this validated fixture/runtime/node warning is handled;
         * every other message follows the untouched default writer. */
        if (!stress_log_fatal(domain, level, message, quirk)) return G_LOG_WRITER_HANDLED;
    }
    return g_log_writer_default(level, fields, count, NULL);
}
static void spin(guint ms)
{
    gint64 end = g_get_monotonic_time() + ms * 1000;
    while (g_get_monotonic_time() < end) { while (g_get_monotonic_time() < end && g_main_context_iteration(NULL, FALSE)) {} g_usleep(1000); }
}
static void write_serial(int fd, const void *data, gsize length)
{
    const guint8 *bytes = data;
    gsize written = 0;
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (written < length && g_get_monotonic_time() < deadline) {
        gssize count = write(fd, bytes + written, length - written);
        if (count > 0) written += (gsize)count;
        else if (count < 0 && errno == EINTR) continue;
        else if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
            g_error("PTY write failed: %s", g_strerror(errno));
        /* The PTY is deliberately nonblocking; let the serial worker and GTK
         * drain it after a short write instead of discarding unsent bytes. */
        if (written < length) spin(2);
    }
    g_assert_cmpuint(written, ==, length);
}
static void expect(int fd, const guint8 *expected, gsize length)
{
    guint8 actual[4096]; gsize total = 0;
    for (guint i = 0; i < 400 && total < length; i++) {
        spin(5); gssize n = read(fd, actual + total, sizeof actual - total); if (n > 0) total += n;
    }
    g_assert_cmpmem(actual, total, expected, length);
}
static void screenshot(GtkWindow *window, const char *name)
{
    const char *directory = g_getenv("TIO_TEST_LAYOUT_DIR"); if (!directory) return;
    spin(350); g_autoptr(GdkPaintable) paintable = gtk_widget_paintable_new(GTK_WIDGET(window));
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), gtk_widget_get_width(GTK_WIDGET(window)), gtk_widget_get_height(GTK_WIDGET(window)));
    g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
    g_autoptr(GdkTexture) texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, NULL);
    g_autofree gchar *path = g_build_filename(directory, name, NULL); g_assert_true(gdk_texture_save_to_png(texture, path));
}
typedef struct { gboolean done; gchar *text; GError *error; } Reply;
static void modbus_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; Reply *reply = data; reply->text = tio_modbus_request_finish(result, &reply->error); reply->done = TRUE;
}
static void replay_event(TioCaptureKind kind, const guint8 *bytes, gsize length, gint64 time_us, gpointer data)
{ (void)time_us; if (kind == TIO_CAPTURE_RX) g_byte_array_append(data, bytes, length); }

typedef struct { int fd; GBytes *request; GByteArray *response; } ModbusPeer;
static gpointer modbus_peer(gpointer data)
{
    ModbusPeer *peer = data;
    gsize length;
    const guint8 *expected = g_bytes_get_data(peer->request, &length);
    guint8 actual[256]; gsize received = 0;
    g_assert_cmpuint(length, <=, sizeof actual);
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (received < length && g_get_monotonic_time() < deadline) {
        struct pollfd wait = {.fd = peer->fd, .events = POLLIN};
        int ready = poll(&wait, 1, 50);
        if (ready < 0 && errno == EINTR) continue;
        g_assert_cmpint(ready, >=, 0);
        if (!ready) continue;
        gssize count = read(peer->fd, actual + received, sizeof actual - received);
        if (count < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        g_assert_cmpint(count, >, 0); received += count;
    }
    g_assert_cmpmem(actual, received, expected, length);
    g_assert_cmpint(write(peer->fd, peer->response->data, peer->response->len), ==, peer->response->len);
    return NULL;
}
static void check_point_stable(GtkWidget *widget, GtkWindow *window, float expected_x, float expected_y)
{
    graphene_point_t origin = GRAPHENE_POINT_INIT(0, 0), point = GRAPHENE_POINT_INIT(0, 0);
    g_assert_true(gtk_widget_compute_point(widget, GTK_WIDGET(window), &origin, &point));
    g_assert_cmpfloat_with_epsilon(point.x, expected_x, 1.0f);
    g_assert_cmpfloat_with_epsilon(point.y, expected_y, 1.0f);
}
static void check_simulated_serial_stability(Tab *tab, GtkWindow *window, int master)
{
    g_test_message("simulated embedded Linux/RTOS/MCU serial stream stability");
    GtkSnapshotQuirk quirk = {tab->scroll, GTK_SCROLLED_WINDOW(gtk_stack_get_child_by_name(tab->console_stack, "terminal")), 0};
    g_atomic_pointer_set(&active_snapshot_quirk, &quirk);
    /* Verify zero vertical bounce across all 6 segmented settings pages. */
    gtk_widget_set_visible(tab->workspace.advanced, TRUE);
    /* A newly shown stack can still have its previous zero allocation while
       the window is waiting for its first layout with the panel visible. */
    GtkWidget *stack = GTK_WIDGET(tab->settings_stack);
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        wait_window_drawn(window);
    } while ((!gtk_widget_get_mapped(stack) || gtk_widget_get_height(stack) == 0)
             && g_get_monotonic_time() < deadline);
    g_assert_true(gtk_widget_get_mapped(stack));
    int base_stack_h = gtk_widget_get_height(stack);
    g_assert_cmpint(base_stack_h, >, 0);
    graphene_point_t origin = GRAPHENE_POINT_INIT(0, 0), console_pt = GRAPHENE_POINT_INIT(0, 0);
    g_assert_true(gtk_widget_compute_point(tab->workspace.console, GTK_WIDGET(window), &origin, &console_pt));
    for (GtkWidget *page = gtk_widget_get_first_child(GTK_WIDGET(tab->settings_stack)); page; page = gtk_widget_get_next_sibling(page)) {
        gtk_stack_set_visible_child(tab->settings_stack, page); wait_window_drawn(window);
        g_assert_cmpint(gtk_widget_get_height(GTK_WIDGET(tab->settings_stack)), ==, base_stack_h);
        check_point_stable(tab->workspace.console, window, console_pt.x, console_pt.y);
    }
    gtk_stack_set_visible_child_name(tab->settings_stack, "connection");
    gtk_widget_set_visible(tab->workspace.advanced, FALSE); wait_window_drawn(window);
    /* Snapshot toolbar and console geometry before high-rate fragmented traffic. */
    graphene_point_t connect_pt = GRAPHENE_POINT_INIT(0, 0), baud_pt = GRAPHENE_POINT_INIT(0, 0);
    g_assert_true(gtk_widget_compute_point(GTK_WIDGET(tab->connect), GTK_WIDGET(window), &origin, &connect_pt));
    g_assert_true(gtk_widget_compute_point(GTK_WIDGET(tab->connection.baud), GTK_WIDGET(window), &origin, &baud_pt));
    g_assert_true(gtk_widget_compute_point(tab->workspace.console, GTK_WIDGET(window), &origin, &console_pt));
    GtkAdjustment *vadj = gtk_scrolled_window_get_vadjustment(tab->scroll);
    double prev_scroll = gtk_adjustment_get_value(vadj);
    guint backward_jumps = 0;
    const char *samples[] = {
        "[    0.412890] INFO kernel: imx8mp-uart 30860000.serial: console ready 115200 8N1\r\n",
        "[    0.428104] DEBUG freertos: sensor_task stack_hwm=312 temp=41.8 voltage=3.304 current=0.412\r\n",
        "[    0.443910] WARN mcu_adc: ch2 rail ripple=18mV threshold=25mV\r\n",
        "[    0.459021] ERROR modbus_rtu: slave=0x04 crc_err=0 timeout_ms=250 retry=1\r\n",
    };
    for (guint i = 0; i < 120; i++) {
        const char *line = samples[i % G_N_ELEMENTS(samples)];
        gsize len = strlen(line);
        for (gsize off = 0; off < len; off += 13) {
            gsize chunk = MIN((gsize)13, len - off);
            write_serial(master, line + off, chunk);
            if ((off / 13) % 2 == 0) spin(4);
            double cur = gtk_adjustment_get_value(vadj);
            if (cur < prev_scroll - 0.5) backward_jumps++;
            prev_scroll = cur;
        }
        if (i == 40 || i == 90) {
            check_point_stable(GTK_WIDGET(tab->connect), window, connect_pt.x, connect_pt.y);
            check_point_stable(GTK_WIDGET(tab->connection.baud), window, baud_pt.x, baud_pt.y);
            check_point_stable(tab->workspace.console, window, console_pt.x, console_pt.y);
        }
    }
    spin(200);
    g_assert_cmpuint(backward_jumps, ==, 0);
    g_assert_true(tio_native_console_checked(tab->follow));
    g_assert_true(tio_ui_at_bottom(vadj));
    g_assert_cmpfloat(gtk_adjustment_get_value(vadj), >, 100.0);
    /* Smooth trackpad scroll up pauses follow and stays pinned during traffic. */
    g_assert_false(tio_native_console_scroll_console(NULL, 0.0, -0.35, tab));
    g_assert_false(tio_native_console_checked(tab->follow));
    g_assert_true(gtk_widget_get_visible(tab->bottom_button));
    double paused = MAX(0.0, gtk_adjustment_get_value(vadj) - 180.0);
    gtk_adjustment_set_value(vadj, paused); spin(60);
    for (guint i = 0; i < 20; i++) {
        const char *extra = "[    1.200000] INFO zephyr: heartbeat ok temp=42.1 voltage=3.301\r\n";
        write_serial(master, extra, strlen(extra));
        spin(10);
    }
    spin(120);
    g_assert_false(tio_native_console_checked(tab->follow));
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(vadj), paused, 1.0);
    /* Back-to-bottom resumes follow cleanly. */
    tio_native_console_back_to_bottom(NULL, tab); spin(80);
    g_assert_true(tio_native_console_checked(tab->follow));
    g_assert_false(gtk_widget_get_visible(tab->bottom_button));
    g_assert_true(tio_ui_at_bottom(vadj));
    /* Connect <-> Disconnect keeps toolbar button positions stable. */
    check_point_stable(GTK_WIDGET(tab->connect), window, connect_pt.x, connect_pt.y);
    check_point_stable(GTK_WIDGET(tab->connection.baud), window, baud_pt.x, baud_pt.y);
    /* Switch to libvterm terminal view and confirm stable scroll & no resize oscillation. */
    gtk_check_button_set_active(tab->highlight_toggle, FALSE); spin(120);
    int term_w = gtk_widget_get_width(GTK_WIDGET(tio_terminal_view(tab->terminal)));
    for (guint i = 0; i < 30; i++) {
        const char *tline = "\033[32mroot@embedded-board:~#\033[0m uptime && free -m\r\n";
        write_serial(master, tline, strlen(tline));
        spin(10);
    }
    spin(120);
    g_assert_cmpint(gtk_widget_get_width(GTK_WIDGET(tio_terminal_view(tab->terminal))), ==, term_w);
    gtk_check_button_set_active(tab->highlight_toggle, TRUE); spin(80);
    g_atomic_pointer_set(&active_snapshot_quirk, NULL);
    g_test_message("Known GTK 4.22.4 internal trough warnings recorded: %u; all serial/layout/scroll assertions passed", quirk.count);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL); gtk_init();
    gtk_test_thread = g_thread_self();
    g_log_set_writer_func(stress_log_writer, NULL, NULL);
    int master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK); g_assert_cmpint(master, >=, 0);
    g_assert_cmpint(grantpt(master), ==, 0); g_assert_cmpint(unlockpt(master), ==, 0);
    g_autofree gchar *device = g_strdup(ptsname(master)); g_autofree gchar *directory = g_dir_make_tmp("tio-tools-ui-XXXXXX", NULL);
    App app = {0}; app.tabs = g_ptr_array_new(); tio_settings_init(&app.settings);
    app.settings_path = g_build_filename(directory, "serial.ini", NULL);
    app.application = gtk_application_new("io.github.keithxc.tio_gui.native.tools.test", G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app.application), NULL, NULL));
    tio_native_console_activate(app.application, &app); wait_window_drawn(app.window); Tab *tab = g_ptr_array_index(app.tabs, 0);
    tio_native_console_text(tab->device, device); gtk_check_button_set_active(tab->reconnect, FALSE); tio_native_console_connect_clicked(NULL, tab);
    for (guint i = 0; i < 200 && !tab->connected; i++) spin(5); g_assert_true(tab->connected);
    g_test_message("quick CRC, delay, cancel on disconnect");
    tio_native_console_replace(&tab->config.quick_payloads[0], "01 03 00 00 00 01"); tab->config.quick_modes[0] = 1;
    tab->config.quick_endings[0] = 0; tab->config.quick_crcs[0] = 2; tab->config.quick_delays[0] = 120;
    tio_native_console_quick_clicked(tab->quick.buttons[0], tab); spin(40); guint8 buffer[32]; g_assert_cmpint(read(master, buffer, sizeof buffer), <=, 0);
    const guint8 expected[] = {1,3,0,0,0,1,0x84,0x0a}; expect(master, expected, sizeof expected);
    tio_native_console_quick_clicked(tab->quick.buttons[0], tab); tio_native_console_stop_tab(tab); spin(180); g_assert_cmpint(read(master, buffer, sizeof buffer), <=, 0);
    tio_native_console_connect_clicked(NULL, tab); for (guint i = 0; i < 200 && !tab->connected; i++) spin(5); g_assert_true(tab->connected);
    g_assert_cmpint(read(master, buffer, sizeof buffer), <=, 0);
    tio_native_console_committed(NULL, "\\", tab); tio_native_console_key_pressed(NULL, GDK_KEY_backslash, 0, 0, tab);
    expect(master, (const guint8 *)"\\\\", 2);
    tio_native_console_key_pressed(NULL, GDK_KEY_A, 0, GDK_CONTROL_MASK | GDK_LOCK_MASK, tab);
    expect(master, (const guint8 *)"\001", 1);
    g_test_message("sequence pause/resume and exact bytes");
    TioSequence *sequence = tio_sequence_new("two steps"); tio_sequence_add(sequence, "00 FF", 1, 0, 0, 50); tio_sequence_add(sequence, "OK", 0, 1, 0, 20);
    tab->sequence_runner = tio_sequence_runner_new(sequence, FALSE, tio_native_console_sequence_send, tab, NULL);
    tio_sequence_runner_pause(tab->sequence_runner, TRUE); spin(80); g_assert_cmpint(read(master, buffer, sizeof buffer), <=, 0);
    tio_sequence_runner_pause(tab->sequence_runner, FALSE); const guint8 sequenced[] = {0,255,'O','K','\n'}; expect(master, sequenced, sizeof sequenced);
    spin(150); g_assert_false(tio_sequence_runner_active(tab->sequence_runner));
    g_ptr_array_add(app.settings.sequences, tio_sequence_encode(sequence, NULL)); tio_sequence_free(sequence);
    g_test_message("Modbus RTU bridge supports repeated requests");
    tio_native_console_modbus_rtu(NULL, tab); g_assert_nonnull(tab->modbus_window);
    TioNativeBridge *owned_bridge = tab->bridge;
    g_autoptr(GError) transfer_error = NULL;
    g_assert_false(tio_native_console_start_transfer(tab, device, FALSE, &transfer_error));
    g_assert_error(transfer_error, G_IO_ERROR, G_IO_ERROR_BUSY);
    g_assert_true(tab->bridge == owned_bridge);
    wait_window_drawn(GTK_WINDOW(tab->modbus_window));
    screenshot(GTK_WINDOW(tab->modbus_window), "macos-modbus.png");
    for (guint pass = 0; pass < 3; pass++) {
        Reply reply = {0}; TioModbusRequest request = {.endpoint=tio_native_bridge_path(tab->bridge), .unit=1, .function=3, .address=pass, .quantity=1};
        g_autoptr(GBytes) frame = tio_modbus_frame(&request, NULL);
        g_autoptr(GByteArray) response = tio_payload_build("01 03 02 00 2A", TRUE, 0, 2, NULL);
        /* A real serial peer responds independently of GTK rendering. Keep the
         * fake device off the UI thread too, without extending product timeouts. */
        ModbusPeer peer = {.fd = master, .request = frame, .response = response};
        GThread *thread = g_thread_new("modbus-peer", modbus_peer, &peer);
        tio_modbus_request_async(&request, NULL, modbus_done, &reply);
        const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
        while (!reply.done && g_get_monotonic_time() < deadline) spin(5);
        g_thread_join(thread);
        g_assert_true(reply.done); g_assert_no_error(reply.error); g_assert_nonnull(strstr(reply.text, "42")); g_free(reply.text); spin(60);
    }
    gtk_window_destroy(GTK_WINDOW(tab->modbus_window)); spin(100); g_assert_null(tab->bridge);
    g_test_message("format streams preserve split ANSI and raw binary");
    TioSerialFormat format; tio_serial_format_init(&format, 1000000);
    g_autoptr(GBytes) prefix = tio_serial_format(&format, (const guint8 *)"\033[3", 3, FALSE, "epoch", TRUE, 2000000);
    g_assert_cmpuint(g_bytes_get_size(prefix), ==, 0);
    g_autoptr(GBytes) plain = tio_serial_format(&format, (const guint8 *)"1mOK\033[0m\n", 9, TRUE, "epoch", TRUE, 2000000);
    gsize size; const char *text_ = g_bytes_get_data(plain, &size); g_assert_cmpmem(text_, size, "[2.000000] OK\n", 14);
    g_test_message("analyzer, sequence, quick editor and advanced layout");
    write_serial(master, "INFO temp=23.5\nERROR test fault\n", 32); spin(100);
    tio_native_console_on_analyzer_clicked(NULL, tab); wait_window_drawn(GTK_WINDOW(tab->analyzer_window)); screenshot(GTK_WINDOW(tab->analyzer_window), "macos-analyzer.png");
    gtk_window_destroy(GTK_WINDOW(tab->analyzer_window)); spin(300);
    tio_native_console_on_sequences_clicked(NULL, tab); wait_window_drawn(GTK_WINDOW(tab->sequence_window)); screenshot(GTK_WINDOW(tab->sequence_window), "macos-sequences.png");
    gtk_window_destroy(GTK_WINDOW(tab->sequence_window)); spin(300);
    tio_native_console_quick_edit(NULL, tab); wait_window_drawn(tab->quick_window); screenshot(tab->quick_window, "macos-quick.png"); gtk_widget_set_visible(GTK_WIDGET(tab->quick_window), FALSE); spin(300);
    gtk_widget_set_visible(tab->workspace.advanced, TRUE); screenshot(app.window, "macos-advanced.png");
    const char *pages[] = {"session", "lines", "reconnect", "transfer", "recording"}; guint page_index = 0;
    for (GtkWidget *page = gtk_widget_get_next_sibling(gtk_stack_get_visible_child(tab->settings_stack)); page; page = gtk_widget_get_next_sibling(page), page_index++) {
        gtk_stack_set_visible_child(tab->settings_stack, page);
        g_autofree gchar *name = g_strdup_printf("macos-advanced-%s.png", pages[MIN(page_index, G_N_ELEMENTS(pages) - 1)]); screenshot(app.window, name);
    }
    g_assert_cmpuint(page_index, ==, G_N_ELEMENTS(pages));
    gtk_stack_set_visible_child_name(tab->settings_stack, "connection");
    gtk_widget_set_visible(tab->workspace.advanced, FALSE); screenshot(app.window, "macos-main.png");
    gtk_check_button_set_active(tab->highlight_toggle, FALSE);
    const char *screen = "\033[?1049h\033[2J\033[HEmbedded Linux console\033[3;4H\033[32mCamera pipeline: running\033[0m\033[5;4H1920 x 1080  |  60 fps\033[7;4H中文终端 / UTF-8\033[?1h";
    write_serial(master, screen, strlen(screen)); spin(200); screenshot(app.window, "macos-terminal.png");
    tio_native_console_key_pressed(NULL, GDK_KEY_Up, 0, 0, tab); expect(master, (const guint8 *)"\033OA", 3);
    gtk_check_button_set_active(tab->follow, FALSE);
    tio_native_console_key_pressed(NULL, GDK_KEY_Return, 0, 0, tab); expect(master, (const guint8 *)"\r", 1);
    g_assert_true(tio_native_console_checked(tab->follow));
    tio_native_console_show_search(NULL, tab); g_assert_true(tio_native_console_checked(tab->highlight_toggle));
    g_assert_true(gtk_search_bar_get_search_mode(tab->search_bar));
    gtk_search_bar_set_search_mode(tab->search_bar, FALSE);
    write_serial(master, "\033[?1049l", 8); spin(80); gtk_check_button_set_active(tab->highlight_toggle, TRUE);
    check_simulated_serial_stability(tab, app.window, master);
    g_test_message("portable settings import refuses live sessions and preserves previous settings backup");
    tio_native_console_text(tab->profile, "board"); tio_native_console_profile_save(NULL, tab);
    g_autofree gchar *portable = g_build_filename(directory, "portable.ini", NULL);
    g_assert_true(tio_settings_export_portable(&app.settings, portable, NULL));
    g_autoptr(GError) busy = NULL; g_assert_false(tio_native_console_import_settings(&app, portable, &busy)); g_assert_error(busy, G_IO_ERROR, G_IO_ERROR_BUSY);
    tio_native_console_stop_tab(tab);
    /* Deliberately make the primary older than .bk, then leave newer edits
     * only in the widgets. Import must back up the complete current workspace. */
    g_autofree gchar *peer = g_strconcat(app.settings_path, ".bk", NULL);
    g_remove(app.settings_path); g_remove(peer);
    tio_native_console_text(tab->baud, "9600"); g_assert_true(tio_native_console_save(&app, NULL));
    tio_native_console_text(tab->baud, "19200"); g_assert_true(tio_native_console_save(&app, NULL));
    TioSettings primary, latest; tio_settings_init(&primary); tio_settings_init(&latest);
    g_assert_true(tio_settings_load_from_file(&primary, app.settings_path, NULL));
    g_assert_true(tio_settings_load_from_store(&latest, app.settings_path, NULL));
    g_assert_cmpstr(((TioSessionConfig *)g_ptr_array_index(primary.tab_configs, 0))->baud, ==, "9600");
    g_assert_cmpstr(((TioSessionConfig *)g_ptr_array_index(latest.tab_configs, 0))->baud, ==, "19200");
    tio_settings_clear(&primary); tio_settings_clear(&latest);
    tio_native_console_text(tab->baud, "38400");
    g_assert_true(tio_native_console_import_settings(&app, portable, NULL)); tab = g_ptr_array_index(app.tabs, 0);
    g_assert_cmpuint(app.settings.profiles->len, ==, 1); g_assert_cmpuint(app.settings.sequences->len, ==, 1);
    g_autofree gchar *backup = g_strconcat(app.settings_path, ".before-import", NULL); g_assert_true(g_file_test(backup, G_FILE_TEST_EXISTS));
    TioSettings previous; tio_settings_init(&previous);
    g_assert_true(tio_settings_load_from_file(&previous, backup, NULL));
    g_assert_cmpuint(previous.tab_configs->len, ==, 1);
    TioSessionConfig *previous_tab = g_ptr_array_index(previous.tab_configs, 0);
    g_assert_cmpstr(previous_tab->device, ==, device); g_assert_cmpstr(previous_tab->baud, ==, "38400");
    g_assert_cmpuint(previous.profiles->len, ==, 1); g_assert_cmpuint(previous.sequences->len, ==, 1);
    tio_settings_clear(&previous);
    g_test_message("failed import preserves the workspace and both damaged store slots");
    g_autofree gchar *primary_contents = NULL, *peer_contents = NULL;
    gsize primary_length = 0, peer_length = 0;
    g_assert_true(g_file_get_contents(app.settings_path, &primary_contents, &primary_length, NULL));
    g_assert_true(g_file_get_contents(peer, &peer_contents, &peer_length, NULL));
    const char damaged[] = "[storage]\nversion=1\nsequence=";
    g_assert_true(g_file_set_contents(app.settings_path, damaged, -1, NULL));
    g_assert_true(g_file_set_contents(peer, damaged, -1, NULL));
    tio_native_console_text(tab->device, "/unpersisted-import-device"); tio_native_console_text(tab->baud, "57600");
    g_autoptr(GError) damaged_error = NULL;
    g_assert_false(tio_native_console_import_settings(&app, portable, &damaged_error));
    g_assert_error(damaged_error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_INVALID_VALUE);
    g_assert_cmpuint(app.tabs->len, ==, 1); g_assert_true(g_ptr_array_index(app.tabs, 0) == tab);
    g_assert_cmpstr(tio_native_console_entry(tab->device), ==, "/unpersisted-import-device");
    g_assert_cmpstr(tio_native_console_entry(tab->baud), ==, "57600");
    g_assert_cmpuint(app.settings.profiles->len, ==, 1); g_assert_cmpuint(app.settings.sequences->len, ==, 1);
    g_autofree gchar *damaged_primary = NULL, *damaged_peer = NULL;
    g_assert_true(g_file_get_contents(app.settings_path, &damaged_primary, NULL, NULL));
    g_assert_true(g_file_get_contents(peer, &damaged_peer, NULL, NULL));
    g_assert_cmpstr(damaged_primary, ==, damaged); g_assert_cmpstr(damaged_peer, ==, damaged);
    /* Restore only this test's isolated store before exercising normal quit. */
    g_assert_true(g_file_set_contents(app.settings_path, primary_contents, primary_length, NULL));
    g_assert_true(g_file_set_contents(peer, peer_contents, peer_length, NULL));
    g_test_message("quit drains asynchronous recording before freeing tabs");
    tio_native_console_text(tab->device, device); gtk_check_button_set_active(tab->reconnect, FALSE); tio_native_console_connect_clicked(NULL, tab);
    for (guint i = 0; i < 200 && !tab->connected; i++) spin(5); g_assert_true(tab->connected);
    g_autofree gchar *capture = g_build_filename(directory, "capture.tiocap", NULL); g_assert_true(tio_native_console_start_capture(tab, capture, NULL));
    const guint8 binary[] = {0,1,17,19,128,255,'\n'}; guint64 before = tab->rx;
    write_serial(master, binary, sizeof binary);
    for (guint i = 0; i < 200 && tab->rx == before; i++) spin(5); g_assert_cmpuint(tab->rx - before, ==, sizeof binary);
    tio_native_console_quit(&app); for (guint i = 0; i < 400 && app.tabs->len; i++) spin(5); g_assert_cmpuint(app.tabs->len, ==, 0);
    g_autoptr(GByteArray) replayed = g_byte_array_new(); TioReplay *replay = tio_replay_new(capture, replay_event, replayed, NULL); g_assert_nonnull(replay);
    for (guint i = 0; i < 400 && !tio_replay_finished(replay); i++) spin(5); g_assert_true(tio_replay_finished(replay));
    g_assert_cmpmem(replayed->data, replayed->len, binary, sizeof binary); tio_replay_free(replay);
    close(master); g_object_unref(app.application); tio_settings_clear(&app.settings); g_ptr_array_unref(app.tabs); g_free(app.settings_path);
    g_autoptr(GDir) contents = g_dir_open(directory, 0, NULL); g_assert_nonnull(contents);
    const char *name;
    while ((name = g_dir_read_name(contents))) {
        g_autofree gchar *path = g_build_filename(directory, name, NULL);
        g_assert_cmpint(g_remove(path), ==, 0);
    }
    g_clear_pointer(&contents, g_dir_close); g_assert_cmpint(g_rmdir(directory), ==, 0);
    g_test_message("Native serial tools acceptance passed"); return 0;
}
