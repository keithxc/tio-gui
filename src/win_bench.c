/* SPDX-License-Identifier: GPL-3.0-only */
#include "win_bench.h"
#include "capture.h"
#include "native_serial_lines.h"
#include "session_request.h"
#include "serial_plotter.h"

static Tab *selected(App *app)
{
    if (app->closing) return NULL;
    GtkWidget *page = gtk_notebook_get_nth_page(app->notebook, gtk_notebook_get_current_page(app->notebook));
    Tab *tab = page ? g_object_get_data(G_OBJECT(page), "tab") : NULL;
    return tab && !tab->closing ? tab : NULL;
}
static void record(Tab *tab, TioCaptureKind kind, const guint8 *data, gsize length, gint64 stamp)
{
    if (!tab->capture || tab->capture_closing || stamp < tab->capture_started) return;
    if (!tio_capture_record(tab->capture, kind, data, length, stamp)) {
        if (!tab->capture_error) tab->capture_error = g_strdup(tio_capture_error(tab->capture));
        tab->capture_closing = TRUE; tio_capture_stop(tab->capture);
        set_status(tab, _("Capture failed; finalizing…"));
    }
}
static void parameters(Tab *tab, gint64 stamp)
{
    g_autofree gchar *value = g_strdup_printf("baud=%s bits=%u stops=%u parity=%u flow=%u",
        entry(tab->baud), choice(tab->bits) + 5, choice(tab->stops) + 1, choice(tab->parity), choice(tab->flow));
    record(tab, TIO_CAPTURE_PARAMETERS, (const guint8 *)value, strlen(value), stamp);
}
static void capture_chosen(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(TioSessionRequest) request = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error);
    Tab *tab = g_object_get_data(G_OBJECT(request->page), "tab");
    if (!tab) return;
    g_object_set_data(G_OBJECT(tab->page), "win-capture-picker", NULL);
    if (tab->closing || tab->app->closing || tab->stopping ||
        tab->connection_generation != request->generation) return;
    if (!file) {
        if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
            !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) set_status(tab, error->message);
        return;
    }
    if (!tab->connected || tab->capture || tab->capture_alert) return;
    g_autofree gchar *path = g_file_get_path(file);
    if (!path) { set_status(tab, _("Choose a local capture file")); return; }
    if (!g_str_has_suffix(path, ".tio-cap")) {
        gchar *with_suffix = g_strconcat(path, ".tio-cap", NULL); g_free(path); path = with_suffix;
    }
    /* Bounded rotation; retention deletes only this recording's owned parts. */
    tab->capture = tio_capture_new(path, 16 * 1024 * 1024, 0, 8, 128 * 1024 * 1024,
        entry(tab->device), &error);
    if (!tab->capture) { set_status(tab, error ? error->message : _("Could not start capture")); return; }
    tab->capture_closing = FALSE;
    g_clear_pointer(&tab->capture_error, g_free);
    gint64 stamp = g_get_monotonic_time(); tab->capture_started = stamp;
    record(tab, TIO_CAPTURE_CONNECT, (const guint8 *)entry(tab->device), strlen(entry(tab->device)), stamp);
    parameters(tab, stamp);
    set_status(tab, tio_capture_automatic_cleanup(tab->capture) ? _("Capture recording started") :
        _("Capture recording started; automatic cleanup unavailable, old parts will be kept"));
}
static void capture_toggle(GtkButton *button, gpointer data)
{
    (void)button; Tab *tab = selected(data); if (!tab) return;
    if (tab->capture) {
        tab->capture_closing = TRUE; tio_capture_stop(tab->capture);
        set_status(tab, _("Finalizing capture…")); return;
    }
    if (tab->capture_alert || g_object_get_data(G_OBJECT(tab->page), "win-capture-picker")) return;
    if (!tab->connected) { set_status(tab, _("Connect this session before recording")); return; }
    g_object_set_data(G_OBJECT(tab->page), "win-capture-picker", GINT_TO_POINTER(1));
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, _("Start capture"));
    gtk_file_dialog_set_initial_name(dialog, "serial.tio-cap");
    gtk_file_dialog_save(dialog, tab->app->window, tab->dialogs, capture_chosen,
        tio_session_request_new(tab->page, tab->connection_generation)); g_object_unref(dialog);
}
static void dismiss_popover(GtkButton *button)
{
    GtkWidget *pop = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
    if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
}
static void plotter(GtkButton *button, gpointer data)
{ dismiss_popover(button); Tab *tab = selected(data); if (tab) tio_plotter_open(tab->page, tab->app->window); }
static void replay(GtkButton *button, gpointer data)
{ dismiss_popover(button); Tab *tab = selected(data); if (tab) win_bench_replay_open(tab); }
static void transfer(GtkButton *button, gpointer data)
{ dismiss_popover(button); Tab *tab = selected(data); if (tab) win_bench_transfer_open(tab); }
void win_bench_menu(GtkWidget *box, App *app)
{
    const char *labels[] = {"Telemetry Plotter…", "Start / stop capture…",
        "Open capture replay…", "XMODEM file transfer…"};
    GCallback callbacks[] = {G_CALLBACK(plotter), G_CALLBACK(capture_toggle), G_CALLBACK(replay), G_CALLBACK(transfer)};
    for (guint i = 0; i < G_N_ELEMENTS(labels); ++i) {
        GtkWidget *button = gtk_button_new_with_label(_(labels[i]));
        gtk_widget_add_css_class(button, "flat");
        gtk_widget_add_css_class(button, "menu-item");
        GtkWidget *child = gtk_button_get_child(GTK_BUTTON(button));
        if (GTK_IS_LABEL(child)) gtk_label_set_xalign(GTK_LABEL(child), 0.0f);
        append(box, button);
        tio_ui_message(button, "i18n-label", labels[i]);
        g_signal_connect(button, "clicked", callbacks[i], app);
    }
}
void win_bench_event(Tab *tab, const TioNativeEvent *event)
{
    win_bench_transfer_event(tab, event);
    gint64 stamp = event->arrival_us > 0 ? event->arrival_us : g_get_monotonic_time();
    if (event->kind == TIO_NATIVE_RX || event->kind == TIO_NATIVE_TX) {
        gsize length; const guint8 *data = g_bytes_get_data(event->bytes, &length);
        if (event->kind == TIO_NATIVE_RX) tio_plotter_feed(tab->page, data, length);
        record(tab, event->kind == TIO_NATIVE_RX ? TIO_CAPTURE_RX : TIO_CAPTURE_TX, data, length, stamp);
    } else if (event->kind == TIO_NATIVE_STATUS && event->connected != tab->connected) {
        const char *device = event->device ? event->device : entry(tab->device);
        record(tab, event->connected ? TIO_CAPTURE_CONNECT : TIO_CAPTURE_DISCONNECT,
            (const guint8 *)device, strlen(device), stamp);
        if (event->connected) parameters(tab, stamp);
    } else if (event->kind == TIO_NATIVE_STATUS && event->connected && event->line_control && event->message) {
        record(tab, TIO_CAPTURE_LINES, (const guint8 *)event->message, strlen(event->message), stamp);
    }
}
static void capture_acknowledged(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) page = data;
    (void)gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL);
    Tab *tab = g_object_get_data(G_OBJECT(page), "tab");
    if (tab) { tab->capture_alert = FALSE; g_clear_pointer(&tab->capture_error, g_free); }
}
void win_bench_tick(Tab *tab)
{
    win_bench_transfer_tick(tab);
    if (tab->capture) {
        const char *error = tio_capture_error(tab->capture);
        if (error) {
            if (!tab->capture_error) tab->capture_error = g_strdup(error);
            tab->capture_closing = TRUE; tio_capture_stop(tab->capture);
        }
        if (!tab->capture_closing && tab->connected) {
            TioNativeLines lines = tio_native_lines(tab->serial);
            if (lines.connected) tio_capture_lines(tab->capture, lines.supported, lines.high,
                lines.acknowledged, g_get_monotonic_time());
        }
        if (tio_capture_finished(tab->capture)) {
            tio_capture_unref(tab->capture); tab->capture = NULL; tab->capture_closing = FALSE;
            if (!tab->capture_error) set_status(tab, _("Capture saved"));
        }
    }
    if (!tab->capture && tab->capture_error && !tab->capture_alert) {
        tab->capture_alert = TRUE;
        GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", tab->capture_error);
        const char *buttons[] = {_("Close"), NULL};
        gtk_alert_dialog_set_buttons(dialog, buttons); gtk_alert_dialog_set_cancel_button(dialog, 0);
        gtk_alert_dialog_choose(dialog, tab->app->window, NULL, capture_acknowledged, g_object_ref(tab->page));
        g_object_unref(dialog);
    }
}
void win_bench_stop(Tab *tab)
{
    win_bench_transfer_stop(tab);
    if (tab->capture && !tab->capture_closing) {
        if (tab->connected) record(tab, TIO_CAPTURE_DISCONNECT, (const guint8 *)"session stopped", 15,
            g_get_monotonic_time());
        tab->capture_closing = TRUE; tio_capture_stop(tab->capture);
    }
}
gboolean win_bench_pending(Tab *tab)
{
    win_bench_tick(tab);
    return tab->capture || tab->capture_alert || win_bench_transfer_busy(tab);
}
void win_bench_shutdown(Tab *tab)
{
    win_bench_transfer_shutdown(tab);
    if (tab->capture) { tio_capture_stop(tab->capture); tio_capture_unref(tab->capture); tab->capture = NULL; }
    g_clear_pointer(&tab->capture_error, g_free);
}
