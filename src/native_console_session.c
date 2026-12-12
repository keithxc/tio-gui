/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_console_private.h"
#include "serial_composer.h"
#include "native_display.h"
#include "crt_display.h"
#include "native_instrument.h"
#include "log_io_ui.h"
#include "serial_tools.h"
#include "session_request.h"
#include "transfer_controls.h"
static void transfer_update(Tab *tab);

static GtkScrolledWindow *visible_console(Tab *tab)
{
    GtkWidget *view = GTK_WIDGET(native_display_active_view(tab));
    return GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(view, GTK_TYPE_SCROLLED_WINDOW));
}

void tio_native_console_follow_bottom(Tab *tab)
{
    if (!native_display_paused(tab) && tio_native_console_checked(tab->follow))
        tio_ui_console_scroll_to_bottom(visible_console(tab));
}
typedef struct { GtkWidget *page; GApplication *application; } LogCompletion;
/* The page can outlive its tab. Resolve it again only on the GTK context. */
static void log_closed(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; LogCompletion *completion = data;
    g_autoptr(GtkWidget) page = completion->page;
    g_application_release(completion->application);
    g_object_unref(completion->application); g_free(completion);
    g_autoptr(GError) error = NULL;
    gboolean ok = tio_log_finish(result, &error);
    Tab *tab = g_object_get_data(G_OBJECT(page), "tab");
    if (!tab) return;
    tab->log_closing = FALSE;
    tab->log_error |= !ok;
    tab->log_io_error = !ok && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK);
    if (tab->closing) return;
    g_autofree gchar *message = tab->log_error ? tio_log_error_text(tab->log_dropped, tab->log_io_error) : NULL;
    tio_native_console_set_status(tab, message ? message : _("Disconnected"));
}
static void start_log(Tab *tab)
{
    if (tab->log && !tab->log_started) {
        tab->log_started = TRUE;
        LogCompletion *completion = g_new(LogCompletion, 1);
        completion->page = g_object_ref(tab->page);
        completion->application = g_object_ref(G_APPLICATION(tab->app->application));
        g_application_hold(completion->application);
        tio_log_start(tab->log, tio_native_console_checked(tab->log_append), log_closed, completion);
    }
}
static void display(Tab *tab, const guint8 *bytes, gsize length, gboolean received)
{
    tio_terminal_feed(tab->terminal, bytes, length);
    if (received && !tio_crt_display_get(tab->page) && gtk_toggle_button_get_active(tab->hex_rx)) {
        GString *hex = g_string_sized_new(length * 3 + 1);
        for (gsize i = 0; i < length; i++) {
            g_string_append_printf(hex, "%02X%s", bytes[i], ++tab->hex_column == 16 ? "\n" : " ");
            tab->hex_column %= 16;
        }
        tio_highlighter_feed(tab->highlighter, (const guint8 *)hex->str, hex->len); g_string_free(hex, TRUE);
    } else {
        g_autoptr(GBytes) formatted = tio_serial_format(&tab->display_format, bytes, length,
            tio_native_console_checked(tab->timestamps), tab->config.timestamp_format, FALSE, g_get_real_time());
        gsize count; const guint8 *data = g_bytes_get_data(formatted, &count);
        tio_highlighter_feed(tab->highlighter, data, count);
    }
}
gboolean tio_native_console_tick(gpointer data)
{
    Tab *tab = data;
    native_display_tick(tab);
    transfer_update(tab);
    gboolean can_send = tab->connected && !tab->bridge && !tab->quick_send_timer && !tio_sequence_runner_active(tab->sequence_runner);
    can_send = can_send && !tio_composer_active(tab->page);
    tio_composer_refresh(tab->page);
    for (guint i = 0; i < 4; i++) tio_ui_set_sensitive_if_changed(GTK_WIDGET(tab->quick.buttons[i]), can_send);
    if (!tab->serial) { native_instrument_refresh(tab); tio_terminal_render(tab->terminal, tio_native_console_checked(tab->follow) && !tio_ui_console_pointer_down(visible_console(tab))); return G_SOURCE_CONTINUE; }
    TioNativeEvent *event;
    /* Bound work per frame; backend has an explicit queue-overflow disconnect. */
    gsize budget = 0; guint events = 0; gboolean log_failed = FALSE, ended = FALSE, displayed = FALSE;
    while (events++ < 256 && budget < 256 * 1024 && (event = tio_native_poll(tab->serial))) {
        if (event->kind == TIO_NATIVE_DONE) { tio_composer_disconnected(tab->page); ended = TRUE; tio_native_event_free(event); continue; }
        if (event->kind == TIO_NATIVE_STATUS) {
            gboolean was_connected = tab->connected;
            if (was_connected != event->connected) ++tab->connection_generation;
            tab->connected = event->connected;
            if (tab->connected) start_log(tab);
            tio_ui_set_connected_visual(tab->connect, tab->status_led, tab->connected);
            if (!tab->connected && (tab->config.reconnect || tab->config.auto_connect))
                gtk_widget_add_css_class(tab->status_led, "is-reconnecting");
            if (event->connected && !was_connected) {
                if (tab->ever_connected) ++tab->reconnect_count;
                tab->ever_connected = TRUE;
                tio_native_console_text(tab->device, event->device); tio_native_console_refresh_clicked(NULL, tab);
                tio_ui_set_label_if_changed(tab->title, *tab->config.tab_name ? tab->config.tab_name : event->device);
                if (tab->config.connection_sound) gtk_widget_error_bell(tab->page);
            }
            if (was_connected != event->connected && tab->config.connection_notify &&
                !gtk_window_is_active(tab->app->window)) {
                g_autoptr(GNotification) notification = g_notification_new(event->connected ? _("Connected") : _("Disconnected"));
                g_notification_set_body(notification, event->device);
                g_application_send_notification(G_APPLICATION(tab->app->application), "serial-connection", notification);
            }
            if (!event->connected) tio_native_console_cancel_sends(tab);
            if (tab->capture && was_connected != event->connected)
                tio_capture_record(tab->capture, event->connected ? TIO_CAPTURE_CONNECT : TIO_CAPTURE_DISCONNECT,
                    (const guint8 *)event->message, event->message ? strlen(event->message) : 0, event->arrival_us);
            /* Typed worker acknowledgements, never RX or queued UI requests. */
            if (tab->capture && event->connected && event->line_control && event->message)
                tio_capture_record(tab->capture, TIO_CAPTURE_LINES, (const guint8 *)event->message,
                    strlen(event->message), event->arrival_us);
            if (!event->connected && !tab->config.reconnect && !tab->config.auto_connect) ended = TRUE;
            tio_ui_device_status(tab->status, tio_native_console_entry(tab->device), event->message);
        } else {
            gsize length; const guint8 *bytes = g_bytes_get_data(event->bytes, &length); budget += length;
            tio_analyzer_record_frame(tab->page, event->kind == TIO_NATIVE_RX, bytes, length, event->arrival_us);
            native_display_feed(tab, event->kind == TIO_NATIVE_RX, bytes, length, event->arrival_us);
            if (tab->capture) tio_capture_record(tab->capture,
                event->kind == TIO_NATIVE_RX ? TIO_CAPTURE_RX : TIO_CAPTURE_TX, bytes, length, event->arrival_us);
            if (event->kind == TIO_NATIVE_RX) {
                tab->rx += length;
                tio_sequence_runner_feed_at(tab->sequence_runner, bytes, length, event->arrival_us);
                tio_log_model_feed(tab->log_model, bytes, length, g_get_real_time());
                if (tab->log) {
                    g_autoptr(GBytes) formatted = tio_serial_format(&tab->log_format, bytes, length,
                        tab->config.timestamps, tab->config.timestamp_format, tab->config.log_strip, g_get_real_time());
                    if (!tio_log_enqueue(tab->log, formatted)) log_failed = TRUE;
                }
                if (tab->bridge) {
                    g_autoptr(GError) error = NULL;
                    if (!tio_native_bridge_receive(tab->bridge, bytes, length, &error)) {
                        tio_transfer_cancel(tab->transfer); tio_native_console_set_status(tab, error->message);
                    }
                } else { display(tab, bytes, length, TRUE); displayed = TRUE; }
            } else { tio_composer_tx(tab->page, length); tab->tx += length; if (tio_native_console_checked(tab->echo)) { display(tab, bytes, length, FALSE); displayed = TRUE; } }
        }
        tio_native_event_free(event);
    }
    native_instrument_refresh(tab);
    tio_terminal_render(tab->terminal, tio_native_console_checked(tab->follow) && !tio_ui_console_pointer_down(visible_console(tab)));
    if (displayed && tio_native_console_checked(tab->highlight_toggle)) tio_native_console_follow_bottom(tab);
    log_failed |= tio_log_failed(tab->log);
    tab->log_error |= log_failed;
    if (!tab->shown_counts || tab->rx != tab->shown_rx || tab->tx != tab->shown_tx) {
        tab->shown_counts = TRUE; tab->shown_rx = tab->rx; tab->shown_tx = tab->tx;
        g_autofree gchar *rx = g_strdup_printf("%" G_GUINT64_FORMAT, tab->rx), *tx = g_strdup_printf("%" G_GUINT64_FORMAT, tab->tx);
        g_autofree gchar *counts = g_strdup_printf(_("RX %s bytes   TX %s bytes"), rx, tx);
        tio_ui_set_label_if_changed(tab->counts, counts);
    }
    if (log_failed && !tab->stopping) {
        tio_native_console_stop_tab(tab);
        if (!tab->log_dropped)
            tio_native_console_set_status(tab, _("Log write failed; session stopped. Check free space and permissions."));
    } else if (ended && !tab->stopping) {
        g_autofree gchar *message = g_strdup(gtk_label_get_text(tab->status));
        if (tio_native_console_stop_tab(tab) && !tab->log_closing) tio_native_console_set_status(tab, message);
    }
    return G_SOURCE_CONTINUE;
}
gboolean tio_native_console_stop_tab(Tab *tab)
{
    tio_composer_disconnected(tab->page);
    tab->stopping = TRUE;
    ++tab->connection_generation;
    tio_native_console_cancel_sends(tab);
    if (tab->modbus_window) gtk_window_destroy(GTK_WINDOW(tab->modbus_window));
    g_clear_pointer(&tab->transfer, tio_transfer_free);
    g_clear_pointer(&tab->bridge, tio_native_bridge_free);
    /* Join first, then drain all confirmed RX/TX events before closing the log. */
    if (tab->serial) {
        TioNativeSerial *s = tab->serial;
        tio_native_finish(s);
        while (tio_native_pending(s)) tio_native_console_tick(tab);
        tab->serial = NULL; tio_native_stop(s);
    }
    if (tab->log) {
        tab->log_error |= tio_log_failed(tab->log);
        tab->log_dropped = tio_log_overflow_bytes(tab->log);
        if (tab->log_started) { tab->log_closing = TRUE; tio_log_close(tab->log); }
        tio_log_unref(tab->log); tab->log = NULL; tab->log_started = FALSE;
    }
    if (tab->capture) tio_capture_stop(tab->capture);
    tab->connected = FALSE;
    tio_ui_set_connected_visual(tab->connect, tab->status_led, FALSE);
    tio_native_console_connection_sensitive(tab, TRUE);
    tio_ui_connection_label(tab->connect, FALSE);
    tab->stopping = FALSE;
    if (tab->log_error) {
        g_autofree gchar *message = tio_log_error_text(tab->log_dropped, tab->log_io_error);
        tio_native_console_set_status(tab, message);
    } else if (tab->log_closing) tio_native_console_set_status(tab, _("Finishing log…"));
    return !tab->log_error;
}
void tio_native_console_connect_clicked(GtkButton *button_, gpointer data)
{
    (void)button_; Tab *tab = data;
    if (tab->serial) { if (tio_native_console_stop_tab(tab) && !tab->log_closing) tio_native_console_set_status(tab, _("Disconnected")); return; }
    if (tab->log_closing) { tio_native_console_set_status(tab, _("Finishing log…")); return; }
    tio_native_console_snapshot(tab);
    for (guint i = 0; i < tab->app->tabs->len; i++) {
        Tab *other = g_ptr_array_index(tab->app->tabs, i);
        if (other != tab && other->serial && !g_ascii_strcasecmp(tio_native_console_entry(other->device), tio_native_console_entry(tab->device))) {
            tio_native_console_set_status(tab, _("This port is already open in another tab")); return;
        }
    }
    char *end = NULL; guint64 baud = g_ascii_strtoull(tio_native_console_entry(tab->baud), &end, 10);
    if (!*tio_native_console_entry(tab->baud) || *end || baud < 1 || baud > 12000000) { tio_native_console_set_status(tab, _("Enter a baud rate between 1 and 12000000")); return; }
    TioNativeConfig config = {.device=tio_native_console_entry(tab->device), .baud=(guint)baud, .bits=tio_native_console_choice(tab->bits) + 5,
        .stops=tio_native_console_choice(tab->stops) + 1, .parity=tio_native_console_choice(tab->parity), .flow=tio_native_console_choice(tab->flow), .reconnect=tio_native_console_checked(tab->reconnect)};
    g_autoptr(GError) error = NULL;
    if (tio_native_console_checked(tab->logging)) {
        if (!*tio_native_console_entry(tab->log_path)) { tio_native_console_set_status(tab, _("Choose a log file first")); return; }
        g_autofree gchar *directory = g_path_get_dirname(tio_native_console_entry(tab->log_path));
        g_mkdir_with_parents(directory, 0700);
        tab->log = tio_log_open_rotating(tio_native_console_entry(tab->log_path),
            &(TioLogRotationPolicy){(guint64)tab->config.log_rotate_mb * 1024 * 1024,
                tab->config.log_rotate_seconds, tab->config.log_keep_files}, &error);
        if (!tab->log) { tio_native_console_set_status(tab, error->message); return; }
    }
    config.auto_connect = tio_native_console_choice(tab->auto_connect); config.exclude_devices = tio_native_console_entry(tab->exclude_devices); config.device_id = tab->config.device_id;
    config.dtr_default = tab->config.dtr_default; config.rts_default = tab->config.rts_default;
    config.output_delay = tab->config.output_delay; config.output_line_delay = tab->config.output_line_delay;
    tio_serial_format_init(&tab->display_format, g_get_real_time()); tio_serial_format_init(&tab->log_format, g_get_real_time());
    tab->started_us = g_get_real_time(); tab->last_line_us = tab->started_us; tab->display_line_start = TRUE;
    tab->serial = tio_native_start(&config, &error);
    if (!tab->serial) { if (tab->log) tio_log_unref(tab->log); tab->log = NULL; tio_native_console_set_status(tab, error->message); return; }
    tab->session_baud = config.baud;
    tab->session_frame_bits = 1 + config.bits + config.stops + (config.parity != 0);
    ++tab->connection_generation; tab->ever_connected = FALSE; tab->reconnect_count = 0;
    tab->log_error = FALSE;
    tab->log_dropped = 0;
    tab->log_io_error = FALSE;

    tio_native_console_connection_sensitive(tab, FALSE); tio_ui_connection_label(tab->connect, TRUE);
    tio_ui_set_connected_visual(tab->connect, tab->status_led, FALSE);
    gtk_widget_add_css_class(tab->status_led, "is-reconnecting");
    gtk_label_set_text(tab->title, *tab->config.tab_name ? tab->config.tab_name : tio_native_console_entry(tab->device)); tio_native_console_set_status(tab, _("Connecting…"));
    if (!tio_native_console_save(tab->app, &error)) tio_native_console_set_status(tab, error->message);
}
gboolean tio_native_console_send_bytes(Tab *tab, GBytes *bytes)
{
    if (tio_composer_active(tab->page) || tab->bridge || tio_sequence_runner_active(tab->sequence_runner) || tab->quick_send_timer) {
        tio_native_console_set_status(tab, _("Stop the current send before starting another")); return FALSE;
    }
    g_autoptr(GError) error = NULL;
    if (!tio_native_send(tab->serial, bytes, &error)) { tio_native_console_set_status(tab, error->message); return FALSE; }
    else if (tab->capture) {
        gsize length; const guint8 *data = g_bytes_get_data(bytes, &length);
        tio_capture_record(tab->capture, TIO_CAPTURE_INPUT, data, length, g_get_monotonic_time());
    }
    return TRUE;
}
void tio_native_console_send_literal(Tab *tab, const char *value)
{
    g_autoptr(GBytes) bytes = g_bytes_new(value, strlen(value)); tio_native_console_send_bytes(tab, bytes);
}
void tio_native_console_send_clicked(GtkWidget *widget, gpointer data)
{
    (void)widget; Tab *tab = data; tio_composer_send(tab->page);
}
void tio_native_console_line_clicked(GtkButton *b, gpointer data)
{
    Tab *tab = data; guint action = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "line"));
    g_autoptr(GError) error = NULL;
    if (!tio_native_line(tab->serial, action / 2, action % 2, &error)) tio_native_console_set_status(tab, error->message);
}
void tio_native_console_clear_clicked(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data;
    tio_highlighter_clear(tab->highlighter);
    tio_log_model_clear(tab->log_model);
    tio_terminal_clear(tab->terminal);
    tio_crt_display_clear(tio_crt_display_get(tab->page));
    tab->hex_column = 0;
}
void tio_native_console_port_selected(GObject *object, GParamSpec *pspec, gpointer data)
{
    (void)pspec; Tab *tab = data;
    GtkStringObject *item = gtk_drop_down_get_selected_item(GTK_DROP_DOWN(object));
    if (item && !tab->serial && !tab->refreshing) tio_native_console_text(tab->device, gtk_string_object_get_string(item));
}
void tio_native_console_refresh_clicked(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data; g_auto(GStrv) devices = tio_native_devices();
    GtkStringList *list = gtk_string_list_new((const char *const *)devices);
    guint target = GTK_INVALID_LIST_POSITION;
    for (guint i = 0; devices[i]; i++) if (!g_strcmp0(devices[i], tio_native_console_entry(tab->device))) target = i;
    if (target == GTK_INVALID_LIST_POSITION && *tio_native_console_entry(tab->device)) {
        gtk_string_list_append(list, tio_native_console_entry(tab->device));
        target = g_list_model_get_n_items(G_LIST_MODEL(list)) - 1;
    }
    tab->refreshing = TRUE;
    tio_ui_sync_string_dropdown(tab->ports, list, target);
    tab->refreshing = FALSE; g_object_unref(list);
    if (!devices[0] && !*tio_native_console_entry(tab->device)) tio_native_console_set_status(tab, _("No serial devices found"));
    if (!*tio_native_console_entry(tab->device) && devices[0]) {
        tio_native_console_text(tab->device, devices[0]); gtk_drop_down_set_selected(tab->ports, 0);
    }
}
void tio_native_console_pulse_clicked(GtkButton *button_, gpointer data)
{
    Tab *tab = data; guint line = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button_), "pulse-line"));
    g_autoptr(GError) error = NULL;
    if (!tio_native_pulse(tab->serial, line, gtk_spin_button_get_value_as_int(tab->pulse_ms), &error)) tio_native_console_set_status(tab, error->message);
}
static gboolean capture_ui_tick(gpointer data)
{
    Tab *tab = data; const char *error = tio_capture_error(tab->capture);
    const char *path = tio_capture_path(tab->capture);
    const char *format = _("Recording: %s");
    if (tio_capture_finished(tab->capture)) format = _("Recording saved: %s");
    else if (!tio_capture_automatic_cleanup(tab->capture))
        format = _("Recording: %s (automatic cleanup unavailable in this directory; all parts are kept)");
    g_autofree gchar *message = error ? g_strdup_printf(_("Recording failed: %s"), error)
        : g_strdup_printf(format, path ? path : "");
    tio_ui_set_label_if_changed(tab->capture_label, message);
    if (tio_capture_finished(tab->capture)) {
        gtk_button_set_label(tab->capture_button, _("Start recording…")); tab->capture_timer = 0; return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}
gboolean tio_native_console_start_capture(Tab *tab, const char *path, GError **error)
{
    if (!tab->connected || (tab->capture && !tio_capture_finished(tab->capture))) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, "Connect first and finish any current recording"); return FALSE;
    }
    tio_native_console_snapshot(tab);
    g_autofree gchar *metadata = g_strdup_printf("device=%s baud=%s bits=%s stops=%s parity=%s flow=%s",
        tab->config.device, tab->config.baud, tab->config.data_bits, tab->config.stop_bits, tab->config.parity, tab->config.flow);
    TioCapture *capture = tio_capture_new(path, (guint64)tab->config.capture_part_mb * 1024 * 1024,
        tab->config.capture_part_seconds, tab->config.capture_keep_files,
        (guint64)tab->config.capture_disk_mb * 1024 * 1024, metadata, error);
    if (!capture) return FALSE;
    g_clear_pointer(&tab->capture, tio_capture_unref); tab->capture = capture;
    tio_capture_record(capture, TIO_CAPTURE_PARAMETERS, (const guint8 *)metadata, strlen(metadata), g_get_monotonic_time());
    tio_capture_record(capture, TIO_CAPTURE_CONNECT, (const guint8 *)tio_native_console_entry(tab->device), strlen(tio_native_console_entry(tab->device)), g_get_monotonic_time());
    gtk_button_set_label(tab->capture_button, _("Stop recording"));
    g_clear_handle_id(&tab->capture_timer, g_source_remove); tab->capture_timer = g_timeout_add(200, capture_ui_tick, tab);
    return TRUE;
}
static void capture_selected(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) page = data; Tab *tab = g_object_get_data(G_OBJECT(page), "tab");
    g_autoptr(GFile) file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, NULL);
    if (!tab || !file) return;
    g_autofree gchar *path = g_file_get_path(file); g_autoptr(GError) error = NULL;
    if (!tio_native_console_start_capture(tab, path, &error)) tio_native_console_set_status(tab, error->message);
}
void tio_native_console_on_capture_clicked(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data;
    if (tab->capture && !tio_capture_finished(tab->capture)) { tio_capture_stop(tab->capture); return; }
    if (!tab->connected) { tio_native_console_set_status(tab, _("Connect before starting a recording")); return; }
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_initial_name(dialog, "serial.tio-cap");
    gtk_file_dialog_save(dialog, tab->app->window, NULL, capture_selected, g_object_ref(tab->page));
}
static void transfer_update(Tab *tab)
{
    if (tab->modbus_window && tab->bridge) {
        g_autoptr(GError) error = NULL;
        if (!tab->connected || !tio_native_bridge_tick(tab->bridge, &error)) {
            gtk_window_destroy(GTK_WINDOW(tab->modbus_window));
            g_clear_pointer(&tab->bridge, tio_native_bridge_free);
        }
        return;
    }
    if (!tab->transfer) { g_clear_pointer(&tab->bridge, tio_native_bridge_free); return; }
    if (!tab->connected) tio_transfer_cancel(tab->transfer);
    if (tab->bridge) {
        g_autoptr(GError) error = NULL;
        tio_native_bridge_transfer_state(tab->bridge, tio_transfer_active(tab->transfer));
        if (!tio_native_bridge_tick(tab->bridge, &error) && !tio_native_bridge_waiting_for_transfer(tab->bridge)) {
            tab->transfer_drain_failed = TRUE;
            tio_transfer_cancel(tab->transfer);
            tio_ui_set_label_if_changed(tab->transfer_status, error->message);
        }
    }
    if (!tab->transfer_drain_failed && (tio_transfer_active(tab->transfer) || !tab->bridge))
        tio_ui_set_label_if_changed(tab->transfer_status, tio_transfer_status(tab->transfer));
    if (!tio_transfer_active(tab->transfer) && tab->bridge) {
        if (!tab->transfer_drain_deadline) tab->transfer_drain_deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
        gboolean drained = tio_native_bridge_drained(tab->bridge);
        if (drained || !tab->connected || g_get_monotonic_time() > tab->transfer_drain_deadline) {
            if (!drained && !tab->transfer_drain_failed) {
                tab->transfer_drain_failed = TRUE;
                if (tio_transfer_success(tab->transfer))
                    tio_ui_set_label_if_changed(tab->transfer_status, _("Transfer delivery incomplete; pending bytes were aborted"));
                else
                    tio_ui_set_label_if_changed(tab->transfer_status, tio_transfer_status(tab->transfer));
            }
            if (drained && !tab->transfer_drain_failed) tio_ui_set_label_if_changed(tab->transfer_status, tio_transfer_status(tab->transfer));
            g_clear_pointer(&tab->bridge, tio_native_bridge_free);
        } else if (!tab->transfer_drain_failed) tio_ui_set_label_if_changed(tab->transfer_status, _("Finishing transfer…"));
    }
}
gboolean tio_native_console_start_transfer(Tab *tab, const char *path, gboolean receive, GError **error)
{
    if (tio_composer_active(tab->page) || !tab->connected || tab->bridge || !tio_native_idle(tab->serial) || tio_transfer_active(tab->transfer) ||
        tio_sequence_runner_active(tab->sequence_runner) || tab->quick_send_timer) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, "Connect and stop pending sends before transferring files"); return FALSE;
    }
    guint protocol = tio_native_console_choice(tab->transfer_protocol);
    guint timeout = gtk_spin_button_get_value_as_int(tab->transfer_timeout);
    TioTransferXmodemOptions options;
    if (!tio_transfer_ui_options(tab->transfer_receive_size, protocol, receive,
        tab->session_baud, tab->session_frame_bits, &options, error)) return FALSE;
    if (!path || !g_path_is_absolute(path) || protocol > 4 || !timeout || timeout > 86400) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("Choose a local transfer path and protocol")); return FALSE;
    }
    g_clear_pointer(&tab->transfer, tio_transfer_free);
    tab->transfer_drain_failed = FALSE;
    tab->transfer_drain_deadline = 0;
    tab->bridge = tio_native_bridge_new(tab->serial, error); if (!tab->bridge) return FALSE;
    tab->transfer = tio_transfer_start_with_options(tio_native_bridge_path(tab->bridge), path, protocol, receive,
        timeout, tio_transfer_is_xmodem(protocol) ? &options : NULL, error);
    if (!tab->transfer) { g_clear_pointer(&tab->bridge, tio_native_bridge_free); return FALSE; }
    return TRUE;
}
static void transfer_selected(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(TioSessionRequest) request = data; Tab *tab = g_object_get_data(G_OBJECT(request->page), "tab");
    gboolean receive = GPOINTER_TO_INT(g_object_get_data(source, "receive"));
    g_autoptr(GFile) file = receive ? gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result, NULL)
        : gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, NULL);
    if (!tab || tab->closing || !file || !tab->connected || request->generation != tab->connection_generation) return;
    g_autofree gchar *path = g_file_get_path(file); g_autoptr(GError) error = NULL;
    if (!path) { gtk_label_set_text(tab->transfer_status, _("Choose a local file")); return; }
    if (!tio_native_console_start_transfer(tab, path, receive, &error)) gtk_label_set_text(tab->transfer_status, error->message);
}
void tio_native_console_transfer_choose(GtkButton *b, gpointer data)
{
    Tab *tab = data; gboolean receive = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "receive"));
    if (!tab->connected || tab->closing) return;
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new(); g_object_set_data(G_OBJECT(dialog), "receive", GINT_TO_POINTER(receive));
    if (receive) gtk_file_dialog_select_folder(dialog, tab->app->window, NULL, transfer_selected, tio_session_request_new(tab->page, tab->connection_generation));
    else gtk_file_dialog_open(dialog, tab->app->window, NULL, transfer_selected, tio_session_request_new(tab->page, tab->connection_generation));
}
void tio_native_console_transfer_cancel(GtkButton *b, gpointer data) { (void)b; Tab *tab = data; tio_transfer_cancel(tab->transfer); }
void tio_native_console_modbus_rtu(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data;
    if (tio_composer_active(tab->page) || !tab->connected || tab->bridge || !tio_native_idle(tab->serial) || tab->quick_send_timer || tio_sequence_runner_active(tab->sequence_runner)) {
        tio_native_console_set_status(tab, _("Connect and stop pending sends before using Modbus RTU")); return;
    }
    g_autoptr(GError) error = NULL;
    tab->bridge = tio_native_bridge_new(tab->serial, &error);
    if (!tab->bridge) { tio_native_console_set_status(tab, error->message); return; }
    tio_native_bridge_reusable(tab->bridge);
    tab->modbus_window = tio_modbus_window(tab->app->window, tio_native_bridge_path(tab->bridge));
    g_object_add_weak_pointer(G_OBJECT(tab->modbus_window), (gpointer *)&tab->modbus_window);
}
