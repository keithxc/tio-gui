/* SPDX-License-Identifier: GPL-3.0-only */
#include "windows_console_private.h"
#include "log_io_ui.h"
#include "windows_console_runtime.h"
#include "windows_console_session.h"
#include "windows_console_tabs.h"

static void connection_sensitive(Tab *tab, gboolean sensitive);

void windows_console_follow_bottom(Tab *tab)
{
    if (checked(tab->follow)) tio_ui_console_scroll_to_bottom(tab->scroll);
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
    set_status(tab, message ? message : _("Disconnected"));
}
static void start_log(Tab *tab)
{
    if (tab->log && !tab->log_started) {
        tab->log_started = TRUE;
        LogCompletion *completion = g_new(LogCompletion, 1);
        completion->page = g_object_ref(tab->page);
        completion->application = g_object_ref(G_APPLICATION(tab->app->application));
        g_application_hold(completion->application);
        tio_log_start(tab->log, TRUE, log_closed, completion);
    }
}
static void display(Tab *tab, const guint8 *bytes, gsize length, gboolean received)
{
    if (received && gtk_toggle_button_get_active(tab->hex_rx)) {
        GString *hex = g_string_sized_new(length * 3 + 1);
        for (gsize i = 0; i < length; i++) {
            g_string_append_printf(hex, "%02X%s", bytes[i], ++tab->hex_column == 16 ? "\n" : " ");
            tab->hex_column %= 16;
        }
        tio_highlighter_feed(tab->highlighter, (const guint8 *)hex->str, hex->len); g_string_free(hex, TRUE);
    } else tio_highlighter_feed(tab->highlighter, bytes, length);
}
gboolean windows_console_tick(gpointer data)
{
    Tab *tab = data;
    tio_ui_set_sensitive_if_changed(GTK_WIDGET(tab->send), tab->connected);
    tio_ui_set_sensitive_if_changed(GTK_WIDGET(tab->send_button), tab->connected);
    for (guint i = 0; i < 4; i++) tio_ui_set_sensitive_if_changed(GTK_WIDGET(tab->quick.buttons[i]), tab->connected);
    if (!tab->serial) return G_SOURCE_CONTINUE;
    TioNativeEvent *event;
    /* Bound work per frame; backend has an explicit queue-overflow disconnect. */
    gsize budget = 0; guint events = 0; gboolean log_failed = FALSE, ended = FALSE, displayed = FALSE;
    while (events++ < 256 && budget < 256 * 1024 && (event = tio_native_poll(tab->serial))) {
        if (event->kind == TIO_NATIVE_DONE) { ended = TRUE; tio_native_event_free(event); continue; }
        if (event->kind == TIO_NATIVE_STATUS) {
            if (tab->connected != event->connected) ++tab->connection_generation;
            tab->connected = event->connected;
            if (tab->connected) start_log(tab);
            tio_ui_set_connected_visual(tab->connect, tab->status_led, tab->connected);
            if (!tab->connected && tab->config.reconnect)
                gtk_widget_add_css_class(tab->status_led, "is-reconnecting");
            if (!event->connected && !tab->config.reconnect) ended = TRUE;
            tio_ui_device_status(tab->status, entry(tab->device), event->message);
        } else {
            gsize length; const guint8 *bytes = g_bytes_get_data(event->bytes, &length); budget += length;
            if (event->kind == TIO_NATIVE_RX) {
                tab->rx += length;
                if (tab->log && !tio_log_enqueue(tab->log, event->bytes)) log_failed = TRUE;
                display(tab, bytes, length, TRUE); displayed = TRUE;
            } else { tab->tx += length; if (checked(tab->echo)) { display(tab, bytes, length, FALSE); displayed = TRUE; } }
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
    }
    if (log_failed && !tab->stopping) {
        windows_console_stop_tab(tab);
        if (!tab->log_dropped)
            set_status(tab, _("Log write failed; session stopped. Check free space and permissions."));
    } else if (ended && !tab->stopping) {
        g_autofree gchar *message = g_strdup(gtk_label_get_text(tab->status));
        if (windows_console_stop_tab(tab) && !tab->log_closing) set_status(tab, message);
    }
    return G_SOURCE_CONTINUE;
}
gboolean windows_console_stop_tab(Tab *tab)
{
    tab->stopping = TRUE;
    ++tab->connection_generation;
    /* Join first, then drain all confirmed RX/TX events before closing the log. */
    if (tab->serial) {
        TioNativeSerial *s = tab->serial;
        tio_native_finish(s);
        while (tio_native_pending(s)) windows_console_tick(tab);
        tab->serial = NULL; tio_native_stop(s);
    }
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
    if (tab->log_closing) { set_status(tab, _("Finishing log…")); return; }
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
        .stops=choice(tab->stops) + 1, .parity=choice(tab->parity), .flow=choice(tab->flow), .reconnect=checked(tab->reconnect)};
    g_autoptr(GError) error = NULL;
    if (checked(tab->logging)) {
        if (!*entry(tab->log_path)) { set_status(tab, _("Choose a log file first")); return; }
        g_autofree gchar *directory = g_path_get_dirname(entry(tab->log_path));
        g_mkdir_with_parents(directory, 0700);
        tab->log = tio_log_open(entry(tab->log_path), &error);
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
    if (!tio_native_send(tab->serial, bytes, &error)) { set_status(tab, error->message); return FALSE; }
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
    if (windows_console_send_text(tab, entry(tab->send), checked(tab->hex_tx), choice(tab->ending))) tio_settings_push_history(&tab->app->settings, entry(tab->send));
}
void windows_console_quick_clicked(GtkButton *b, gpointer data)
{
    Tab *tab = data; guint i = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "index"));
    windows_console_send_text(tab, tab->config.quick_payloads[i], tab->config.quick_modes[i], tab->config.quick_endings[i]);
}
void windows_console_line_clicked(GtkButton *b, gpointer data)
{
    Tab *tab = data; guint action = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "line"));
    g_autoptr(GError) error = NULL;
    if (!tio_native_line(tab->serial, action / 2, action % 2, &error)) set_status(tab, error->message);
}
void windows_console_clear_clicked(GtkButton *b, gpointer data) { (void)b; Tab *tab = data; tio_highlighter_clear(tab->highlighter); tab->hex_column = 0; }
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
    GtkWidget *page = data; Tab *tab = g_object_get_data(G_OBJECT(page), "tab");
    g_autoptr(GFile) file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(dialog), result, NULL);
    if (file && tab && !tab->closing && !tab->serial) {
        g_autofree gchar *path = g_file_get_path(file); text(tab->log_path, path);
    }
    g_object_unref(page);
}
void windows_console_log_choose(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, _("Receive log (raw bytes, append)"));
    gtk_file_dialog_set_initial_name(dialog, "serial.log");
    gtk_file_dialog_save(dialog, tab->app->window, NULL, log_selected, g_object_ref(tab->page)); g_object_unref(dialog);
}
static void connection_sensitive(Tab *tab, gboolean sensitive)
{
    GtkWidget *widgets[] = {GTK_WIDGET(tab->connection.device), GTK_WIDGET(tab->connection.baud),
        GTK_WIDGET(tab->connection.custom_baud), GTK_WIDGET(tab->connection.refresh),
        GTK_WIDGET(tab->device), GTK_WIDGET(tab->bits), GTK_WIDGET(tab->stops), GTK_WIDGET(tab->parity),
        GTK_WIDGET(tab->flow), GTK_WIDGET(tab->reconnect), GTK_WIDGET(tab->logging), GTK_WIDGET(tab->log_path)};
    for (guint i = 0; i < G_N_ELEMENTS(widgets); i++) gtk_widget_set_sensitive(widgets[i], sensitive);
}
