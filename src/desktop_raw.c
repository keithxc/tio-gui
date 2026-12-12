/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_display.h"
#include "desktop_internal.h"
#include "desktop_instrument.h"
#include "desktop_composer.h"
#include <gio/gunixsocketaddress.h>
#include <sys/un.h>

#define TIO_GUI_RAW_CONNECT_INTERVAL_MS 50
/* tio creates the socket before it opens the device, but the GUI still has to
   wait for it. Give up after two seconds rather than retrying forever. */
#define TIO_GUI_RAW_CONNECT_ATTEMPTS 40

/* Refcounted so a read that is already in flight cannot outlive the session:
   the tab drops its reference and clears `tab`, and the pending callback then
   sees a detached tap and only releases the last reference. */
static TioRawTap *raw_tap_ref(TioRawTap *tap)
{
    tap->reference_count++;
    return tap;
}

static void raw_tap_unref(TioRawTap *tap)
{
    if (--tap->reference_count > 0) {
        return;
    }
    g_clear_pointer(&tap->sending, g_bytes_unref);
    g_clear_object(&tap->cancellable);
    g_clear_object(&tap->connection);
    g_free(tap);
}

/* Detach the tap from its session. Any read still in flight is cancelled and
   releases its own reference when the callback runs. */
void raw_tap_stop(TioTab *tab)
{
    desktop_instrument_lines_cancel(tab);
    tio_composer_disconnected(tab->content);
    if (tab->content) g_object_set_data(G_OBJECT(tab->content), "tio-composer-write-token", NULL);
    ++tab->connection_generation;
    tio_transfer_cancel(tab->transfer);
    if (tab->capture) {
        const char *message = "Session stopped";
        tio_capture_record(tab->capture, TIO_CAPTURE_DISCONNECT, (const guint8 *)message, strlen(message), g_get_monotonic_time());
        tio_capture_stop(tab->capture);
    }
    g_clear_pointer(&tab->line_command_path, g_free);
    if (tab->line_script_paths) {
        for (guint i = 0; i < tab->line_script_paths->len; ++i)
            g_unlink(g_ptr_array_index(tab->line_script_paths, i));
        g_clear_pointer(&tab->line_script_paths, g_ptr_array_unref);
    }
    g_clear_pointer(&tab->sequence_runner, tio_sequence_runner_free);
    if (tab->quick_send_timer) {
        g_source_remove(tab->quick_send_timer);
        tab->quick_send_timer = 0;
    }
    g_clear_pointer(&tab->quick_pending, g_byte_array_unref);
    if (tab->raw_connect_timer != 0) {
        g_source_remove(tab->raw_connect_timer);
        tab->raw_connect_timer = 0;
    }
    if (tab->raw != NULL) {
        TioRawTap *tap = tab->raw;
        tab->raw = NULL;
        tap->tab = NULL;
        g_cancellable_cancel(tap->cancellable);
        raw_tap_unref(tap);
    }
    if (tab->socket_path != NULL) {
        g_unlink(tab->socket_path);
        g_clear_pointer(&tab->socket_path, g_free);
    }
}

/* Keep follow updates synchronous with received data. A fixed batching timer
   can split a serial burst across display frames and change scroll cadence. */
void update_highlight_display(TioTab *tab, const guint8 *bytes, gsize length)
{
    tio_highlighter_feed(tab->highlighter, bytes, length);
    if (tab->highlight_follow) scroll_highlight_to_bottom(tab);
    tab->highlight_pending = !tab->highlight_follow;
    update_scroll_button(tab);
}

static void on_raw_tap_read(GObject *source, GAsyncResult *result, gpointer user_data)
{
    TioRawTap *tap = user_data;
    g_autoptr(GError) error = NULL;
    gssize count = g_input_stream_read_finish(G_INPUT_STREAM(source), result, &error);

    if (tap->tab == NULL) {
        raw_tap_unref(tap);
        return;
    }
    if (count <= 0) {
        /* Zero is EOF: tio exited or closed the socket. An error other than
           cancellation ends the tap too; the session itself is unaffected. */
        g_clear_pointer(&tap->tab->sequence_runner, tio_sequence_runner_free);
        desktop_instrument_lines_cancel(tap->tab);
        tap->tab->raw = NULL;
        ++tap->tab->connection_generation;
        tio_composer_disconnected(tap->tab->content);
        tap->tab = NULL;
        g_cancellable_cancel(tap->cancellable);
        raw_tap_unref(tap); /* session ownership */
        raw_tap_unref(tap); /* read callback ownership */
        return;
    }

    desktop_display_feed(tap->tab, TRUE, tap->buffer, (gsize)count, g_get_monotonic_time());
    tap->tab->rx_bytes += (guint64)count;
    tio_sequence_runner_feed(tap->tab->sequence_runner, tap->buffer, (gsize)count);
    for (gssize index = 0; index < count; ++index) {
        if (tap->buffer[index] == '\n') {
            tap->tab->rx_lines++;
        }
    }
    update_highlight_display(tap->tab, tap->buffer, (gsize)count);
    tio_analyzer_record_frame(tap->tab->content, TRUE, tap->buffer, (gsize)count, g_get_monotonic_time());
    if (tap->tab->capture) tio_capture_record(tap->tab->capture, TIO_CAPTURE_RX, tap->buffer, (gsize)count, g_get_monotonic_time());
    if (tap->tab->log_model) tio_log_model_feed(tap->tab->log_model, tap->buffer, (gsize)count, g_get_real_time());
    raw_tap_read(tap);
    raw_tap_unref(tap);
}

void raw_tap_read(TioRawTap *tap)
{
    GInputStream *stream = g_io_stream_get_input_stream(G_IO_STREAM(tap->connection));
    g_input_stream_read_async(stream,
                              tap->buffer,
                              sizeof tap->buffer,
                              /* Let input and GTK layout/redraw run between
                                 bounded chunks of a continuously ready stream. */
                              G_PRIORITY_DEFAULT_IDLE,
                              tap->cancellable,
                              on_raw_tap_read,
                              raw_tap_ref(tap));
}

static gboolean raw_tap_try_connect(gpointer user_data)
{
    TioTab *tab = user_data;

    if (tab->socket_path == NULL || tab->child_pid <= 0) {
        tab->raw_connect_timer = 0;
        return G_SOURCE_REMOVE;
    }
    if (!g_file_test(tab->socket_path, G_FILE_TEST_EXISTS)) {
        if (++tab->raw_connect_attempts >= TIO_GUI_RAW_CONNECT_ATTEMPTS) {
            tab->raw_connect_timer = 0;
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }

    g_autoptr(GSocketAddress) address = g_unix_socket_address_new(tab->socket_path);
    g_autoptr(GSocketClient) client = g_socket_client_new();
    g_autoptr(GError) error = NULL;
    /* A local unix socket connects immediately or not at all, so this does not
       block the main loop in any meaningful way. */
    GSocketConnection *connection =
        g_socket_client_connect(client, G_SOCKET_CONNECTABLE(address), NULL, &error);
    if (connection == NULL) {
        if (++tab->raw_connect_attempts >= TIO_GUI_RAW_CONNECT_ATTEMPTS) {
            tab->raw_connect_timer = 0;
            return G_SOURCE_REMOVE;
        }
        return G_SOURCE_CONTINUE;
    }

    TioRawTap *tap = g_new0(TioRawTap, 1);
    tap->reference_count = 1;
    tap->tab = tab;
    tap->connection = connection;
    tap->cancellable = g_cancellable_new();
    tab->raw = tap;
    tio_composer_refresh(tab->content);
    raw_tap_read(tap);

    tab->raw_connect_timer = 0;
    return G_SOURCE_REMOVE;
}

/* Connect as soon as the session starts: the socket only carries what arrives
   after a client attaches, and the device banner is the part worth having. */
void raw_tap_start(TioTab *tab)
{
    if (tab->socket_path == NULL) {
        return;
    }
    tab->raw_connect_attempts = 0;
    if (raw_tap_try_connect(tab)) {
        tab->raw_connect_timer =
            g_timeout_add(TIO_GUI_RAW_CONNECT_INTERVAL_MS, raw_tap_try_connect, tab);
    }
}

/* One socket per session, so several sessions never collide.

   Returns NULL when no usable path exists, and the session then runs without a
   tap: losing the byte counters is acceptable, refusing to connect is not. A
   unix socket path is capped at sizeof(struct sockaddr_un.sun_path), and tio
   refuses to start at all if it is handed a longer one. */
void send_bytes(TioTab *tab, const char *data, gsize length)
{
    if (tio_composer_active(tab->content) || tab->child_pid <= 0 || length == 0 || tio_transfer_active(tab->transfer)) {
        return;
    }
    if (tab->capture) tio_capture_record(tab->capture, TIO_CAPTURE_INPUT, (const guint8 *)data, length, g_get_monotonic_time());
    vte_terminal_feed_child(tab->terminal, data, (gssize)length);
}

/* Binary payloads use the socket: the pty interprets Ctrl-T as a command. */
static void on_payload_written(GObject *source, GAsyncResult *result, gpointer data)
{
    TioRawTap *tap = data;
    g_autoptr(GError) error = NULL;
    gsize written = 0;
    gboolean ok = g_output_stream_write_all_finish(G_OUTPUT_STREAM(source), result, &written, &error);
    if (written && tap->tab) {
        const guint8 *bytes = g_bytes_get_data(tap->sending, NULL);
        desktop_display_feed(tap->tab, FALSE, bytes, written, g_get_monotonic_time());
        tio_analyzer_record_frame(tap->tab->content, FALSE, bytes, written, g_get_monotonic_time());
    }
    if (ok && tap->tab && tap->tab->capture) {
        gsize length;
        const guint8 *bytes = g_bytes_get_data(tap->sending, &length);
        tio_capture_record(tap->tab->capture, TIO_CAPTURE_TX, bytes, length, g_get_monotonic_time());
    }
    if (ok && tap->tab && tap->tab->log_model) {
        gsize length;
        const guint8 *bytes = g_bytes_get_data(tap->sending, &length);
        GByteArray payload = {(guint8 *)bytes, (guint)length};
        g_autofree gchar *preview = tio_payload_preview(&payload);
        tio_log_model_command(tap->tab->log_model, preview, g_get_real_time());
    }
    g_clear_pointer(&tap->sending, g_bytes_unref);
    tap->send_failed = !ok;
    if (tap->tab) tio_desktop_composer_written(tap->tab, ok);
    if (tap->tab) {
        if (ok) {
            g_autofree gchar *message = g_strdup_printf(_("Sent %zu bytes to tio"), written);
            set_status(tap->tab, message);
        } else {
            g_autofree gchar *message = g_strdup_printf(_("Send failed after %zu bytes: %s"), written, error->message);
            set_status(tap->tab, message);
        }
    }
    raw_tap_unref(tap);
}

gboolean send_payload(TioTab *tab, const GByteArray *bytes)
{
    TioRawTap *tap = tab->raw;
    if (tio_transfer_active(tab->transfer)) { set_status(tab, _("Stop file transfer before sending commands")); return FALSE; }
    if (tab->child_pid <= 0 || !tap || (tab->connection_checked && !tab->observed_connected)) {
        set_status(tab, _("Serial data channel is not ready"));
        return FALSE;
    }
    if (tap->sending) {
        set_status(tab, _("A send is still in progress"));
        return FALSE;
    }
    if (!bytes->len) return TRUE;
    tap->sending = g_bytes_new(bytes->data, bytes->len);
    g_output_stream_write_all_async(g_io_stream_get_output_stream(G_IO_STREAM(tap->connection)),
        g_bytes_get_data(tap->sending, NULL), bytes->len, G_PRIORITY_DEFAULT,
        tap->cancellable, on_payload_written, raw_tap_ref(tap));
    return TRUE;
}
