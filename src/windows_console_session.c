/* SPDX-License-Identifier: GPL-3.0-only */
#include "windows_console_private.h"
#include "log_io_ui.h"
#include "windows_console_runtime.h"
#include "windows_console_session.h"
#include "windows_console_tabs.h"
#include "session_request.h"
#include "win_wave.h"
#include "serial_composer.h"
#include "win_bench.h"

static void connection_sensitive(Tab *tab, gboolean sensitive);

void windows_console_follow_bottom(Tab *tab)
{
    if (checked(tab->follow)) tio_ui_console_scroll_to_bottom(tab->scroll);
}
typedef struct { GWeakRef page; GApplication *application; guint64 generation; } LogCompletion;
/* The page can outlive its tab. Resolve it again only on the GTK context. */
static void log_closed(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; LogCompletion *completion = data;
    g_autoptr(GtkWidget) page = g_weak_ref_get(&completion->page);
    guint64 generation = completion->generation;
    g_weak_ref_clear(&completion->page);
    g_application_release(completion->application);
    g_object_unref(completion->application); g_free(completion);
    g_autoptr(GError) error = NULL;
    gboolean ok = tio_log_finish(result, &error);
    Tab *tab = page ? g_object_get_data(G_OBJECT(page), "tab") : NULL;
    if (!tab || generation != tab->log_generation) return;
    tab->log_closing = FALSE;
    tab->log_error |= !ok;
    tab->log_io_error = !ok && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK);
    if (tab->closing) return;
    g_autofree gchar *message = tab->log_error ? tio_log_error_text(tab->log_dropped, tab->log_io_error) : NULL;
    set_status(tab, message ? message : _("Disconnected"));
}
static void start_log(Tab *tab)
{
    if (tab->log && !tab->log_started) {
        tab->log_started = TRUE;
        LogCompletion *completion = g_new(LogCompletion, 1);
        g_weak_ref_init(&completion->page, tab->page);
        completion->generation = ++tab->log_generation;
        completion->application = g_object_ref(G_APPLICATION(tab->app->application));
        g_application_hold(completion->application);
        tio_log_start(tab->log, TRUE, log_closed, completion);
    }
}
gboolean windows_console_tick(gpointer data)
{
    Tab *tab = data;
    tio_composer_refresh(tab->page);
    win_wave_display_tick(tab);
    if (!tab->serial) { win_bench_tick(tab); return G_SOURCE_CONTINUE; }
    TioNativeEvent *event;
    /* Bound work per frame; backend has an explicit queue-overflow disconnect. */
    gsize budget = 0; guint events = 0; gboolean log_failed = FALSE, ended = FALSE, displayed = FALSE;
    while (events++ < 256 && budget < 256 * 1024 && (event = tio_native_poll(tab->serial))) {
        win_bench_event(tab, event);
        if (event->kind == TIO_NATIVE_DONE) { ended = TRUE; tio_native_event_free(event); continue; }
        if (event->kind == TIO_NATIVE_STATUS) {
            if (tab->connected != event->connected) ++tab->connection_generation;
            tab->connected = event->connected;
            if (!tab->connected) win_wave_stop(tab);
            if (tab->connected) start_log(tab);
            tio_ui_set_connected_visual(tab->connect, tab->status_led, tab->connected);
            if (!tab->connected && tab->config.reconnect)
                gtk_widget_add_css_class(tab->status_led, "is-reconnecting");
            if (!event->connected && !tab->config.reconnect) ended = TRUE;
            tio_ui_device_status(tab->status, entry(tab->device), event->message);
        } else {
            gsize length; const guint8 *bytes = g_bytes_get_data(event->bytes, &length); budget += length;
            win_wave_display_feed(tab, event->kind == TIO_NATIVE_RX, bytes, length, event->arrival_us);
            if (event->kind == TIO_NATIVE_RX) {
                tab->rx += length;
                win_wave_received(tab, bytes, length, event->arrival_us);
                if (tab->log && !tio_log_enqueue(tab->log, event->bytes)) log_failed = TRUE;
                tio_highlighter_feed(tab->highlighter, bytes, length); displayed = TRUE;
            } else { tab->tx += length; tio_composer_tx(tab->page, length); if (checked(tab->echo)) { tio_highlighter_feed(tab->highlighter, bytes, length); displayed = TRUE; } }
        }
        tio_native_event_free(event);
    }
    if (displayed) windows_console_follow_bottom(tab);
    log_failed |= tio_log_failed(tab->log);
    tab->log_error |= log_failed;
    if (!tab->shown_counts || tab->rx != tab->shown_rx || tab->tx != tab->shown_tx) {
        tab->shown_counts = TRUE; tab->shown_rx = tab->rx; tab->shown_tx = tab->tx;
        g_autofree gchar *rx = g_strdup_printf("%" G_GUINT64_FORMAT, tab->rx), *tx = g_strdup_printf("%" G_GUINT64_FORMAT, tab->tx);
        g_autofree gchar *counts = g_strdup_printf(_("RX %s bytes   TX %s bytes"), rx, tx);
        tio_ui_set_label_if_changed(tab->counts, counts);
        gtk_widget_set_visible(GTK_WIDGET(tab->counts), TRUE);
    }
    if (log_failed && !tab->stopping) {
        windows_console_stop_tab(tab);
        if (!tab->log_dropped)
            set_status(tab, _("Log write failed; session stopped. Check free space and permissions."));
    } else if (ended && !tab->stopping) {
        g_autofree gchar *message = g_strdup(gtk_label_get_text(tab->status));
        if (windows_console_stop_tab(tab) && !tab->log_closing) set_status(tab, message);
    }
    win_bench_tick(tab);
    return G_SOURCE_CONTINUE;
}
gboolean windows_console_stop_tab(Tab *tab)
{
    tab->stopping = TRUE;
    win_bench_transfer_stop(tab);
    win_wave_stop(tab);
    ++tab->connection_generation;
    /* Join first, then drain all confirmed RX/TX events before closing the log. */
    if (tab->serial) {
        TioNativeSerial *s = tab->serial;
        tio_native_finish(s);
        while (tio_native_pending(s)) windows_console_tick(tab);
        tab->serial = NULL; tio_native_stop(s);
    }
    win_bench_stop(tab);
    if (tab->log) {
        tab->log_error |= tio_log_failed(tab->log);
        tab->log_dropped = tio_log_overflow_bytes(tab->log);
        if (tab->log_started) { tab->log_closing = TRUE; tio_log_close(tab->log); }
        tio_log_unref(tab->log); tab->log = NULL; tab->log_started = FALSE;
    }
    tab->connected = FALSE;
    tio_ui_set_connected_visual(tab->connect, tab->status_led, FALSE);
    connection_sensitive(tab, TRUE);
    tio_ui_connection_label(tab->connect, FALSE);
    tab->stopping = FALSE;
    if (tab->log_error) {
        g_autofree gchar *message = tio_log_error_text(tab->log_dropped, tab->log_io_error);
        set_status(tab, message);
    } else if (tab->log_closing) set_status(tab, _("Finishing log…"));
    return !tab->log_error;
}
void windows_console_connect_clicked(GtkButton *button_, gpointer data)
{
    (void)button_; Tab *tab = data;
    if (tab->serial) { if (windows_console_stop_tab(tab) && !tab->log_closing) set_status(tab, _("Disconnected")); return; }
    if (win_bench_pending(tab)) { set_status(tab, _("Finishing capture or transfer…")); return; }
    if (tab->log_closing) { set_status(tab, _("Finishing log…")); return; }
    if (!*entry(tab->device)) { set_status(tab, _("Choose a serial port first")); return; }
    windows_console_snapshot(tab);
    for (guint i = 0; i < tab->app->tabs->len; i++) {
        Tab *other = g_ptr_array_index(tab->app->tabs, i);
        if (other != tab && other->serial && !g_ascii_strcasecmp(entry(other->device), entry(tab->device))) {
            set_status(tab, _("This port is already open in another tab")); return;
        }
    }
    char *end = NULL; guint64 baud = g_ascii_strtoull(entry(tab->baud), &end, 10);
    if (!*entry(tab->baud) || *end || baud < 1 || baud > 12000000) { set_status(tab, _("Enter a baud rate between 1 and 12000000")); return; }
    TioNativeConfig config = {.device=entry(tab->device), .baud=(guint)baud, .bits=choice(tab->bits) + 5,
        .stops=choice(tab->stops) + 1, .parity=choice(tab->parity), .flow=choice(tab->flow), .reconnect=checked(tab->reconnect),
        .dtr_default=tab->config.dtr_default, .rts_default=tab->config.rts_default,
        .output_delay=tab->config.output_delay, .output_line_delay=tab->config.output_line_delay,
        .auto_connect=tab->config.auto_connect, .exclude_devices=tab->config.exclude_devices};
    g_autoptr(GError) error = NULL;
    if (checked(tab->logging)) {
        if (!*entry(tab->log_path)) { set_status(tab, _("Choose a log file first")); return; }
        g_autofree gchar *directory = g_path_get_dirname(entry(tab->log_path));
        g_mkdir_with_parents(directory, 0700);
        tab->log = tio_log_open_rotating(entry(tab->log_path),
            &(TioLogRotationPolicy){(guint64)tab->config.log_rotate_mb * 1024 * 1024,
                tab->config.log_rotate_seconds, tab->config.log_keep_files}, &error);
        if (!tab->log) { set_status(tab, error->message); return; }
    }
    tab->serial = tio_native_start(&config, &error);
    if (!tab->serial) { if (tab->log) tio_log_unref(tab->log); tab->log = NULL; set_status(tab, error->message); return; }
    ++tab->connection_generation; tab->ever_connected = FALSE; tab->log_error = FALSE;
    tab->log_dropped = 0;
    tab->log_io_error = FALSE;

    connection_sensitive(tab, FALSE); tio_ui_connection_label(tab->connect, TRUE);
    tio_ui_set_connected_visual(tab->connect, tab->status_led, FALSE);
    gtk_widget_add_css_class(tab->status_led, "is-reconnecting");
    gtk_label_set_text(tab->title, entry(tab->device)); set_status(tab, _("Connecting…"));
    if (!windows_console_save(tab->app, &error)) set_status(tab, error->message);
}
gboolean windows_console_send_bytes(Tab *tab, GBytes *bytes)
{
    g_autoptr(GError) error = NULL;
    if (!tab->connected || tab->closing || tab->stopping) { set_status(tab, _("Connect this session before sending")); return FALSE; }
    if (win_wave_busy(tab) || !tio_native_send_ready(tab->serial)) { set_status(tab, _("Stop the current send before starting another")); return FALSE; }
    if (!tio_native_send_exclusive(tab->serial, bytes, &error)) { set_status(tab, error->message); return FALSE; }
    return TRUE;
}
gboolean windows_console_send_text(Tab *tab, const char *value, gboolean hex, guint ending)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GByteArray) payload = tio_payload_build(value, hex, ending, 0, &error);
    if (!payload) { set_status(tab, error->message); return FALSE; }
    g_autoptr(GBytes) bytes = g_bytes_new(payload->data, payload->len); return windows_console_send_bytes(tab, bytes);
}
void windows_console_send_clicked(GtkWidget *widget, gpointer data)
{
    (void)widget; Tab *tab = data;
    tio_composer_send(tab->page);
}
void windows_console_clear_clicked(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data;
    tio_highlighter_clear(tab->highlighter);
    win_wave_display_clear(tab);
}
void windows_console_port_selected(GObject *object, GParamSpec *pspec, gpointer data)
{
    (void)pspec; Tab *tab = data;
    GtkStringObject *item = gtk_drop_down_get_selected_item(GTK_DROP_DOWN(object));
    if (item && !tab->serial && !tab->refreshing) text(tab->device, gtk_string_object_get_string(item));
}
void windows_console_refresh_clicked(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data; g_auto(GStrv) devices = tio_native_devices();
    GtkStringList *list = gtk_string_list_new((const char *const *)devices);
    guint target = GTK_INVALID_LIST_POSITION;
    for (guint i = 0; devices[i]; i++) if (!g_strcmp0(devices[i], entry(tab->device))) target = i;
    if (target == GTK_INVALID_LIST_POSITION && *entry(tab->device)) {
        gtk_string_list_append(list, entry(tab->device));
        target = g_list_model_get_n_items(G_LIST_MODEL(list)) - 1;
    }
    tab->refreshing = TRUE; tio_ui_sync_string_dropdown(tab->ports, list, target);
    tab->refreshing = FALSE; g_object_unref(list);
    if (!devices[0] && !*entry(tab->device)) set_status(tab, _("No serial devices found"));
    if (!*entry(tab->device) && devices[0]) {
        text(tab->device, devices[0]); gtk_drop_down_set_selected(tab->ports, 0);
    }
}
void windows_console_profile_save(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data; if (!*entry(tab->profile)) { set_status(tab, _("Enter a profile name")); return; }
    windows_console_snapshot(tab); tio_settings_store_profile(&tab->app->settings, entry(tab->profile), &tab->config);
    g_autoptr(GError) error = NULL; set_status(tab, windows_console_save(tab->app, &error) ? _("Profile saved") : error->message);
}
void windows_console_profile_load(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data; TioProfile *profile = tio_settings_find_profile(&tab->app->settings, entry(tab->profile));
    if (profile) windows_console_new_tab(tab->app, &profile->session); else set_status(tab, _("Profile not found; enter its saved name"));
}
static void log_selected(GObject *dialog, GAsyncResult *result, gpointer data)
{
    g_autoptr(TioSessionRequest) request = data;
    Tab *tab = g_object_get_data(G_OBJECT(request->page), "tab");
    g_autoptr(GFile) file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(dialog), result, NULL);
    if (file && tab && !tab->closing && !tab->serial && request->generation == tab->connection_generation) {
        g_autofree gchar *path = g_file_get_path(file); text(tab->log_path, path);
    }
}
void windows_console_log_choose(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, _("Receive log (raw bytes, append)"));
    gtk_file_dialog_set_initial_name(dialog, "serial.log");
    gtk_file_dialog_save(dialog, tab->app->window, tab->dialogs, log_selected, tio_session_request_new(tab->page, tab->connection_generation)); g_object_unref(dialog);
}
static void connection_sensitive(Tab *tab, gboolean sensitive)
{
    GtkWidget *widgets[] = {GTK_WIDGET(tab->connection.device), GTK_WIDGET(tab->connection.baud),
        GTK_WIDGET(tab->connection.custom_baud), GTK_WIDGET(tab->connection.refresh),
        GTK_WIDGET(tab->device), GTK_WIDGET(tab->bits), GTK_WIDGET(tab->stops), GTK_WIDGET(tab->parity),
        GTK_WIDGET(tab->flow), GTK_WIDGET(tab->dtr_default), GTK_WIDGET(tab->rts_default), GTK_WIDGET(tab->reconnect), GTK_WIDGET(tab->logging), GTK_WIDGET(tab->log_path)};
    for (guint i = 0; i < G_N_ELEMENTS(widgets); i++) gtk_widget_set_sensitive(widgets[i], sensitive);
}
