/* SPDX-License-Identifier: GPL-3.0-only */
#define _XOPEN_SOURCE 600
#define _DEFAULT_SOURCE
#include "native_console_private.h"
#include "serial_tools.h"
#include "serial_composer.h"
#include "crt_display.h"
#include "sequence_ui_types.h"
#include "native_ui_wait.h"
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

/* The configured build TMPDIR owns all fixture files. XDG isolation is set up
 * before GTK/GLib cache user paths. Only the fixture PTY is ever opened. */
static void spin(guint ms)
{
    gint64 end = g_get_monotonic_time() + ms * 1000;
    while (g_get_monotonic_time() < end) {
        while (g_get_monotonic_time() < end && g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
}
#define WAIT_UNTIL(condition) G_STMT_START { \
    gint64 deadline_ = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND; \
    while (!(condition) && g_get_monotonic_time() < deadline_) spin(2); \
    g_assert_true(condition); \
} G_STMT_END

static void peer_write(int fd, const void *data, gsize length)
{
    const guint8 *bytes = data;
    gsize sent = 0;
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (sent < length && g_get_monotonic_time() < deadline) {
        ssize_t n = write(fd, bytes + sent, length - sent);
        if (n > 0) sent += n;
        else if (n < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)
            g_error("PTY write: %s", g_strerror(errno));
        if (sent < length) spin(2);
    }
    g_assert_cmpuint(sent, ==, length);
}

static void peer_expect(int fd, const void *bytes, gsize length)
{
    guint8 actual[512];
    gsize used = 0;
    g_assert_cmpuint(length, <=, sizeof actual);
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (used < length && g_get_monotonic_time() < deadline) {
        ssize_t n = read(fd, actual + used, sizeof actual - used);
        if (n > 0) used += n;
        else if (n < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)
            g_error("PTY read: %s", g_strerror(errno));
        if (used < length) spin(2);
    }
    g_assert_cmpmem(actual, used, bytes, length);
}

/* Check continuously over several timer periods, rather than one empty read.
 * Linux returns EIO on a master while its slave is closed; that is quiescence. */
static void peer_quiet(int fd, guint ms)
{
    gint64 deadline = g_get_monotonic_time() + ms * 1000;
    do {
        guint8 bytes[512];
        ssize_t n = read(fd, bytes, sizeof bytes);
        g_assert_cmpint(n, <=, 0);
        if (n < 0) g_assert_true(errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK || errno == EIO);
        spin(2);
    } while (g_get_monotonic_time() < deadline);
}

static GtkWidget *button_named(GtkWidget *root, const char *label)
{
    if (GTK_IS_BUTTON(root) && !g_strcmp0(gtk_button_get_label(GTK_BUTTON(root)), label)) return root;
    for (GtkWidget *child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = button_named(child, label);
        if (found) return found;
    }
    return NULL;
}

static void click_named(GtkWidget *root, const char *label)
{
    GtkWidget *button = button_named(root, label);
    g_assert_nonnull(button);
    g_assert_true(gtk_widget_is_sensitive(button));
    g_signal_emit_by_name(button, "clicked");
}

static gboolean has_label(GtkWidget *root, const char *text)
{
    if (GTK_IS_LABEL(root) && !g_strcmp0(gtk_label_get_text(GTK_LABEL(root)), text)) return TRUE;
    for (GtkWidget *child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child))
        if (has_label(child, text)) return TRUE;
    return FALSE;
}

/* XDG consumers and capture retention may create nested directories. Only
 * traverse this fixture's private root, and never follow a symlink. */
static void remove_fixture(const char *directory)
{
    g_autoptr(GDir) contents = g_dir_open(directory, 0, NULL);
    g_assert_nonnull(contents);
    const char *name;
    while ((name = g_dir_read_name(contents))) {
        g_autofree gchar *path = g_build_filename(directory, name, NULL);
        if (!g_file_test(path, G_FILE_TEST_IS_SYMLINK) && g_file_test(path, G_FILE_TEST_IS_DIR))
            remove_fixture(path);
        else
            g_assert_cmpint(g_remove(path), ==, 0);
    }
    g_clear_pointer(&contents, g_dir_close);
    g_assert_cmpint(g_rmdir(directory), ==, 0);
}

static gchar *view_text(GtkTextView *view)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    return gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
}

static void connect_tab(Tab *tab)
{
    g_assert_null(tab->serial);
    /* Observe the slave before the application acquires TIOCEXCL. */
    int slave = open(tio_native_console_entry(tab->device), O_RDWR | O_NOCTTY | O_NONBLOCK);
    g_assert_cmpint(slave, >=, 0);
    g_signal_emit_by_name(tab->connect, "clicked");
    WAIT_UNTIL(tab->connected);
    /* Verify the settings actually applied by the connected backend. */
    struct termios attrs;
    g_assert_cmpint(tcgetattr(slave, &attrs), ==, 0);
    g_assert_cmpint(attrs.c_lflag & (ECHO | ICANON), ==, 0);
    close(slave);
}

static void disconnect_tab(Tab *tab)
{
    g_signal_emit_by_name(tab->connect, "clicked");
    WAIT_UNTIL(!tab->serial && !tab->log_closing);
    g_assert_false(tab->connected);
    g_assert_false(tab->log_error);
}

static void page_finalized(gpointer data, GObject *object)
{
    (void)object; *(gboolean *)data = TRUE;
}

static GtkWidget *choice_with(GtkWidget *root, const char *item)
{
    if (GTK_IS_DROP_DOWN(root)) {
        GListModel *model = gtk_drop_down_get_model(GTK_DROP_DOWN(root));
        if (GTK_IS_STRING_LIST(model)) {
            for (guint i = 0; i < g_list_model_get_n_items(model); ++i)
                if (!g_strcmp0(gtk_string_list_get_string(GTK_STRING_LIST(model), i), item)) return root;
        }
    }
    for (GtkWidget *child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = choice_with(child, item);
        if (found) return found;
    }
    return NULL;
}

static GtkSpinButton *number_named(GtkWidget *root, const char *label)
{
    if (GTK_IS_LABEL(root) && !g_strcmp0(gtk_label_get_text(GTK_LABEL(root)), label)) {
        GtkWidget *pair = gtk_widget_get_parent(root);
        for (GtkWidget *child = gtk_widget_get_first_child(pair); child; child = gtk_widget_get_next_sibling(child))
            if (GTK_IS_SPIN_BUTTON(child)) return GTK_SPIN_BUTTON(child);
    }
    for (GtkWidget *child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child)) {
        GtkSpinButton *found = number_named(child, label);
        if (found) return found;
    }
    return NULL;
}

static void timed_setup(Tab *tab, guint interval, guint count)
{
    GtkWidget *mode = choice_with(tab->page, "ASCII (escapes)");
    GtkWidget *crc = choice_with(tab->page, "Sum8");
    GtkSpinButton *delay = number_named(tab->page, "ms");
    GtkSpinButton *limit = number_named(tab->page, "Count");
    g_assert_nonnull(mode); g_assert_nonnull(crc); g_assert_nonnull(delay); g_assert_nonnull(limit);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(mode), 1);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(crc), 2);
    gtk_drop_down_set_selected(tab->ending, 0);
    gtk_spin_button_set_value(delay, interval);
    gtk_spin_button_set_value(limit, count);
    tio_native_console_text(tab->send, "01 03 00 00 00 01");
}

/* Match the public choice text rather than assuming the two ASCII modes
 * share semantics. Plain ASCII must preserve backslashes on the real wire. */
static void select_choice(GtkWidget *choice, const char *text)
{
    g_assert_nonnull(choice);
    GtkStringList *items = GTK_STRING_LIST(gtk_drop_down_get_model(GTK_DROP_DOWN(choice)));
    for (guint i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(items)); ++i) {
        if (!g_strcmp0(gtk_string_list_get_string(items, i), text)) {
            gtk_drop_down_set_selected(GTK_DROP_DOWN(choice), i); return;
        }
    }
    g_error("Missing choice: %s", text);
}

static void check_literal(Tab *tab, int master)
{
    g_test_message("ASCII sends literal backslashes; ASCII (escapes) decodes them");
    GtkWidget *mode = choice_with(tab->page, "ASCII (escapes)");
    GtkWidget *crc = choice_with(tab->page, "Sum8");
    select_choice(crc, "None");
    gtk_drop_down_set_selected(tab->ending, 0);
    select_choice(mode, "ASCII");
    const char text[] = "A\\n\\x00";
    guint64 tx = tab->tx;
    tio_native_console_text(tab->send, text);
    WAIT_UNTIL(gtk_widget_is_sensitive(GTK_WIDGET(tab->send_button)));
    g_signal_emit_by_name(tab->send_button, "clicked");
    peer_expect(master, text, sizeof text - 1);
    WAIT_UNTIL(!tio_composer_active(tab->page));
    g_assert_cmpuint(tab->tx, ==, tx + sizeof text - 1);
    select_choice(mode, "ASCII (escapes)");
    WAIT_UNTIL(gtk_widget_is_sensitive(GTK_WIDGET(tab->send_button)));
    g_signal_emit_by_name(tab->send, "activate");
    const guint8 decoded[] = {'A', '\n', 0};
    peer_expect(master, decoded, sizeof decoded);
    WAIT_UNTIL(!tio_composer_active(tab->page));
    g_assert_cmpuint(tab->tx, ==, tx + sizeof text - 1 + sizeof decoded);
    peer_quiet(master, 100);
}

static const guint8 frame[] = {1, 3, 0, 0, 0, 1, 0x84, 0x0a};
/* Decode the visible dual rows, allowing any worker fragmentation. Assertions
 * about whole ASCII strings would accidentally depend on PTY read boundaries. */
static GByteArray *direction_bytes(const char *rows, const char *direction)
{
    GByteArray *bytes = g_byte_array_new();
    g_auto(GStrv) lines = g_strsplit(rows, "\n", -1);
    g_autofree gchar *marker = g_strdup_printf("%s  ", direction);
    for (guint i = 0; lines[i]; ++i) {
        const char *hex = lines[i];
        while (g_ascii_isspace(*hex)) ++hex;
        if (*hex == '[') {
            const char *end = strchr(hex, ']');
            g_assert_nonnull(end);
            hex = end + 1;
            while (g_ascii_isspace(*hex)) ++hex;
        }
        /* Timestamp-off rows start directly with RX/TX. Blank continuation
         * prefixes are valid too; ASCII payload must never supply a marker. */
        if (!g_str_has_prefix(hex, marker)) continue;
        hex += strlen(marker);
        const char *separator = strstr(hex, " | ");
        g_assert_nonnull(separator);
        for (guint j = 0; j < 16 && hex + 2 < separator; ++j, hex += 3) {
            if (hex[0] == ' ') break;
            gint high = g_ascii_xdigit_value(hex[0]), low = g_ascii_xdigit_value(hex[1]);
            g_assert_cmpint(high, >=, 0); g_assert_cmpint(low, >=, 0);
            guint8 byte = (high << 4) | low; g_byte_array_append(bytes, &byte, 1);
        }
    }
    return bytes;
}

static void check_timed(Tab *tab, int master)
{
    g_test_message("inline HEX + known Modbus CRC: exactly two completed frames");
    timed_setup(tab, 120, 2);
    guint64 tx = tab->tx;
    click_named(tab->page, "Auto");
    peer_expect(master, frame, sizeof frame);
    WAIT_UNTIL(tab->tx == tx + sizeof frame);
    g_assert_true(tio_composer_active(tab->page));
    /* The first confirmed write must not immediately schedule the second. */
    peer_quiet(master, 40);
    peer_expect(master, frame, sizeof frame);
    WAIT_UNTIL(!tio_composer_active(tab->page));
    g_assert_cmpuint(tab->tx, ==, tx + 2 * sizeof frame);
    g_assert_true(has_label(tab->page, "#2"));
    peer_quiet(master, 300);

    g_test_message("malformed inline HEX cannot start single or periodic output");
    guint history = tab->app->settings.history->len;
    tio_native_console_text(tab->send, "01 0G 3");
    spin(30);
    g_assert_false(gtk_widget_is_sensitive(GTK_WIDGET(tab->send_button)));
    GtkWidget *periodic = button_named(tab->page, "Auto");
    g_assert_nonnull(periodic); g_assert_false(gtk_widget_is_sensitive(periodic));
    g_signal_emit_by_name(tab->send, "activate");
    g_signal_emit_by_name(periodic, "clicked");
    peer_quiet(master, 300);
    g_assert_false(tio_composer_active(tab->page));
    g_assert_cmpuint(tab->app->settings.history->len, ==, history);
    g_assert_cmpuint(tab->tx, ==, tx + 2 * sizeof frame);

    g_test_message("Stop cancels an unlimited timer after its confirmed write");
    timed_setup(tab, 400, 0);
    click_named(tab->page, "Auto");
    peer_expect(master, frame, sizeof frame);
    WAIT_UNTIL(tab->tx == tx + 3 * sizeof frame);
    click_named(tab->page, "Stop");
    WAIT_UNTIL(!tio_composer_active(tab->page));
    g_assert_nonnull(button_named(tab->page, "Auto"));
    g_assert_true(has_label(tab->page, "#1"));
    peer_quiet(master, 900);
    g_assert_cmpuint(tab->tx, ==, tx + 3 * sizeof frame);

    g_test_message("disconnect cancels repeat; reconnect never revives the old timer");
    guint64 generation = tab->connection_generation;
    timed_setup(tab, 400, 0);
    click_named(tab->page, "Auto");
    peer_expect(master, frame, sizeof frame);
    WAIT_UNTIL(tab->tx == tx + 4 * sizeof frame);
    disconnect_tab(tab);
    g_assert_false(tio_composer_active(tab->page));
    peer_quiet(master, 500);
    connect_tab(tab);
    g_assert_cmpuint(tab->connection_generation, !=, generation);
    /* Model completion of an asynchronous clipboard request from the old
     * connection. It must never enqueue bytes on the replacement serial. */
    tio_native_console_paste_text(tab->page, generation, "STALE");
    peer_quiet(master, 900);
    g_assert_false(tio_composer_active(tab->page));
}

typedef struct { GByteArray *rx, *tx; } Recorded;
static void recorded(TioCaptureKind kind, const guint8 *data, gsize length,
                     gint64 time, gpointer user)
{
    (void)time; Recorded *r = user;
    if (kind == TIO_CAPTURE_RX) g_byte_array_append(r->rx, data, length);
    if (kind == TIO_CAPTURE_TX) g_byte_array_append(r->tx, data, length);
}

static void check_freeze_expect(Tab *tab, int master, const char *log)
{
    g_test_message("freeze keeps PTY RX, Expect and logging alive; resume shows directional rows");
    GtkWidget *mode = choice_with(tab->page, "HEX + ASCII");
    g_assert_nonnull(mode);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(mode), TIO_DISPLAY_HEX);
    TioCrtDisplay *display = tio_crt_display_get(tab->page);
    g_assert_nonnull(display);
    WAIT_UNTIL(tio_crt_display_active_view(display) != NULL);
    g_autofree gchar *capture_path = g_strconcat(log, ".tiocap", NULL);
    g_autoptr(GError) error = NULL;
    g_assert_true(tio_native_console_start_capture(tab, capture_path, &error));
    g_assert_no_error(error);
    guint64 rx = tab->rx;
    /* This old match must not satisfy an Expect armed by a later write. */
    peer_write(master, "READY\n", 6);
    WAIT_UNTIL(tab->rx == rx + 6);
    spin(50);
    g_assert_cmpstr(gtk_stack_get_visible_child_name(tab->console_stack), ==, "display-dual");
    gboolean highlight = gtk_check_button_get_active(tab->highlight_toggle);
    gtk_check_button_set_active(tab->highlight_toggle, !highlight);
    g_assert_true(gtk_widget_get_mapped(GTK_WIDGET(tio_crt_display_active_view(display))));
    tio_native_console_follow_bottom(tab);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(mode), TIO_DISPLAY_DUAL);
    click_named(tab->page, "Pause");
    g_assert_true(tio_crt_display_paused(display));
    GtkTextView *frozen = tio_crt_display_active_view(display);
    gtk_check_button_set_active(tab->highlight_toggle, highlight);
    g_assert_cmpstr(gtk_stack_get_visible_child_name(tab->console_stack), ==, "display-frozen");
    g_assert_true(gtk_widget_get_mapped(GTK_WIDGET(frozen)));
    g_autofree gchar *before = view_text(frozen);

    TioSequence *sequence = tio_sequence_new("PTY expect after write");
    tio_sequence_add(sequence, "PING", 0, 0, 0, 0);
    TioSequenceStep *step = g_ptr_array_index(sequence->steps, 0);
    step->expect_mode = 1; g_free(step->expect); step->expect = g_strdup("READY"); step->timeout_ms = 3000;
    tio_sequence_add(sequence, "NEXT", 0, 0, 0, 0);
    g_assert_true(tio_sequence_validate(sequence, NULL));
    g_ptr_array_add(tab->app->settings.sequences, tio_sequence_encode(sequence, NULL));
    tio_sequence_free(sequence);
    tio_native_console_on_sequences_clicked(NULL, tab);
    g_assert_nonnull(tab->sequence_window);
    wait_window_drawn(GTK_WINDOW(tab->sequence_window));
    SequenceEditor *editor = g_object_get_data(G_OBJECT(tab->sequence_window), "sequence-editor");
    g_assert_nonnull(editor);
    gtk_drop_down_set_selected(editor->saved, tab->app->settings.sequences->len - 1);
    click_named(tab->sequence_window, "Load");
    click_named(tab->sequence_window, "Run");
    peer_expect(master, "PING", 4);
    g_assert_true(tio_sequence_runner_active(tab->sequence_runner));
    peer_quiet(master, 100);
    peer_write(master, "REA", 3);
    WAIT_UNTIL(tab->rx == rx + 9);
    peer_quiet(master, 80);
    peer_write(master, "DY\n", 3);
    peer_expect(master, "NEXT", 4);
    WAIT_UNTIL(!tio_sequence_runner_active(tab->sequence_runner));
    peer_quiet(master, 100);
    peer_write(master, "FROZEN-TAIL\n", 12);
    WAIT_UNTIL(tab->rx == rx + 24);
    g_autofree gchar *after = view_text(frozen);
    g_assert_cmpstr(after, ==, before);
    gtk_window_destroy(GTK_WINDOW(tab->sequence_window));

    /* A normal disconnect flushes the real log while the visible snapshot is
     * still frozen. All received bytes, including the split match, survive. */
    disconnect_tab(tab);
    g_autofree gchar *logged = NULL; gsize length = 0;
    g_assert_true(g_file_get_contents(log, &logged, &length, NULL));
    const char expected[] = "READY\nREADY\nFROZEN-TAIL\n";
    g_assert_cmpmem(logged, length, expected, sizeof expected - 1);
    WAIT_UNTIL(tio_capture_finished(tab->capture));
    g_assert_null(tio_capture_error(tab->capture));
    g_autoptr(GByteArray) recorded_rx = g_byte_array_new();
    g_autoptr(GByteArray) recorded_tx = g_byte_array_new();
    Recorded recording = {recorded_rx, recorded_tx};
    TioReplay *replay = tio_replay_load(tio_capture_path(tab->capture), recorded, &recording, &error);
    g_assert_no_error(error); g_assert_nonnull(replay);
    tio_replay_speed(replay, 100);
    tio_replay_pause(replay, FALSE);
    WAIT_UNTIL(tio_replay_finished(replay));
    g_assert_cmpmem(recorded_rx->data, recorded_rx->len, expected, sizeof expected - 1);
    g_assert_cmpmem(recorded_tx->data, recorded_tx->len, "PINGNEXT", 8);
    tio_replay_free(replay);
    g_assert_true(tio_crt_display_paused(display));
    click_named(tab->page, "Resume");
    g_assert_false(tio_crt_display_paused(display));
    spin(50);
    GtkTextView *dual = tio_crt_display_active_view(display);
    g_assert_nonnull(dual);
    g_autofree gchar *rows = view_text(dual);
    g_autoptr(GByteArray) received = direction_bytes(rows, "RX");
    g_autoptr(GByteArray) transmitted = direction_bytes(rows, "TX");
    g_assert_cmpmem(received->data, received->len, expected, sizeof expected - 1);
    g_assert_cmpuint(transmitted->len, >=, 8);
    g_assert_cmpmem(transmitted->data + transmitted->len - 8, 8, "PINGNEXT", 8);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(dual);
    GtkTextTagTable *tags = gtk_text_buffer_get_tag_table(buffer);
    GtkTextTag *rx_tag = gtk_text_tag_table_lookup(tags, "display-rx");
    GtkTextTag *tx_tag = gtk_text_tag_table_lookup(tags, "display-tx");
    g_assert_nonnull(rx_tag); g_assert_nonnull(tx_tag);
    gboolean saw_rx = FALSE, saw_tx = FALSE;
    GtkTextIter iter; gtk_text_buffer_get_start_iter(buffer, &iter);
    do {
        saw_rx |= gtk_text_iter_has_tag(&iter, rx_tag);
        saw_tx |= gtk_text_iter_has_tag(&iter, tx_tag);
    } while (gtk_text_iter_forward_char(&iter));
    g_assert_true(saw_rx); g_assert_true(saw_tx);
    g_assert_false(tio_native_console_checked(tab->echo));
}

int main(int argc, char **argv)
{
    /* CTest's configured TMPDIR is also used by the other native tests. Set
     * XDG homes ourselves; callers need not prepare private config/data dirs. */
    g_autofree gchar *directory = g_dir_make_tmp("serial-crt-XXXXXX", NULL);
    g_assert_nonnull(directory);
    g_assert_true(g_setenv("XDG_CONFIG_HOME", directory, TRUE));
    g_assert_true(g_setenv("XDG_DATA_HOME", directory, TRUE));
    g_assert_true(g_setenv("XDG_CACHE_HOME", directory, TRUE));
    g_assert_true(g_setenv("GSETTINGS_BACKEND", "memory", TRUE));
    g_test_init(&argc, &argv, NULL);
    gtk_init();
    int master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    g_assert_cmpint(master, >=, 0);
    g_assert_cmpint(grantpt(master), ==, 0); g_assert_cmpint(unlockpt(master), ==, 0);
    g_autofree gchar *device = g_strdup(ptsname(master));
    g_assert_nonnull(device);
    g_autofree gchar *log = g_build_filename(directory, "received.bin", NULL);
    App app = {0};
    app.tabs = g_ptr_array_new(); tio_settings_init(&app.settings);
    tio_native_console_replace(&app.settings.language, "en");
    tio_native_console_native_language("en");
    app.settings_path = g_build_filename(directory, "settings.ini", NULL);
    app.application = gtk_application_new("io.github.keithxc.tio_gui.crt.workflow.test", G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app.application), NULL, NULL));
    tio_native_console_activate(app.application, &app);
    wait_window_drawn(app.window);
    g_assert_cmpuint(app.tabs->len, ==, 1);
    Tab *tab = g_ptr_array_index(app.tabs, 0);
    /* All reconnects explicitly use the owned PTY; device auto-selection stays off. */
    tio_native_console_text(tab->device, device);
    gtk_drop_down_set_selected(tab->auto_connect, 0);
    gtk_check_button_set_active(tab->reconnect, FALSE);
    gtk_check_button_set_active(tab->echo, FALSE);
    gtk_check_button_set_active(tab->logging, TRUE);
    gtk_check_button_set_active(tab->log_append, TRUE);
    gtk_check_button_set_active(tab->timestamps, FALSE);
    gtk_check_button_set_active(tab->log_strip, FALSE);
    tio_native_console_text(tab->log_path, log);
    connect_tab(tab);
    g_assert_nonnull(g_object_get_data(G_OBJECT(tab->page), "tio-composer"));
    check_literal(tab, master);
    check_timed(tab, master);
    check_freeze_expect(tab, master, log);

    g_test_message("closing a live repeating tab cancels every future send");
    gtk_check_button_set_active(tab->logging, FALSE);
    connect_tab(tab);
    /* Create the spare before starting the timer: GTK layout latency must not
     * accidentally consume a full repeat interval during test preparation. */
    tio_native_console_new_tab(&app, &app.settings.defaults);
    g_assert_cmpuint(app.tabs->len, ==, 2);
    timed_setup(tab, 400, 0);
    guint64 tx = tab->tx;
    click_named(tab->page, "Auto");
    peer_expect(master, frame, sizeof frame);
    WAIT_UNTIL(tab->tx == tx + sizeof frame);
    gboolean finalized = FALSE;
    g_object_weak_ref(G_OBJECT(tab->page), page_finalized, &finalized);
    GtkWidget *closed_page = g_object_ref(tab->page);
    guint64 closed_generation = tab->connection_generation;
    tio_native_console_remove_tab(tab);
    WAIT_UNTIL(app.tabs->len == 1);
    g_assert_null(g_object_get_data(G_OBJECT(closed_page), "tab"));
    tio_native_console_paste_text(closed_page, closed_generation, "CLOSED");
    g_object_unref(closed_page);
    WAIT_UNTIL(finalized);
    peer_quiet(master, 900);
    Tab *spare = g_ptr_array_index(app.tabs, 0);
    tio_native_console_text(spare->device, device);
    gtk_drop_down_set_selected(spare->auto_connect, 0);
    gtk_check_button_set_active(spare->reconnect, FALSE);
    gtk_check_button_set_active(spare->logging, FALSE);
    connect_tab(spare);
    peer_quiet(master, 900);
    disconnect_tab(spare);
    tio_native_console_quit(&app);
    WAIT_UNTIL(app.tabs->len == 0);
    close(master);
    g_object_unref(app.application); tio_settings_clear(&app.settings);
    g_ptr_array_unref(app.tabs); g_free(app.settings_path);
    remove_fixture(directory);
    g_test_message("Native CRT + PTY workflow passed");
    return 0;
}
