/* SPDX-License-Identifier: GPL-3.0-only */
#include "win_wave.h"
#include "crt_display.h"
#include "crt_mouse.h"
#include "crt_lines.h"
#include "native_serial_lines.h"
#include "windows_console_session.h"
#include "windows_console_runtime.h"

static Tab *resolve(GtkWidget *page)
{ Tab *tab = g_object_get_data(G_OBJECT(page), "tab"); return tab && !tab->closing ? tab : NULL; }
static GtkTextView *active_view(Tab *tab)
{
    GtkTextView *view = tio_crt_display_active_view(tio_crt_display_get(tab->page));
    return view ? view : tab->view;
}
static gchar *snapshot(gpointer user, gint *top)
{ Tab *tab = user; tio_highlighter_flush(tab->highlighter); return tio_crt_display_snapshot_text(tab->view, top); }
static void live(gpointer user, guint mode, gboolean bottom)
{
    Tab *tab = user; tab->display_mode = mode;
    tab->config.hex_output = mode == 1;
    gtk_stack_set_visible_child(tab->display_stack, tab->live_console);
    if (bottom) windows_console_follow_bottom(tab);
}
static guint64 generation(GtkWidget *host)
{ Tab *tab = resolve(host); return tab ? tab->connection_generation + 1 : 0; }
static gboolean connected(GtkWidget *host)
{ Tab *tab = resolve(host); return tab && tab->connected && !tab->stopping && !win_wave_busy(tab) &&
    tio_native_send_ready(tab->serial); }
static gboolean enabled(GtkWidget *host)
{ Tab *tab = resolve(host); return tab && tab->app->settings.crt_mouse; }
static gchar *selected_text(GtkWidget *host)
{
    Tab *tab = resolve(host); if (!tab) return NULL;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(active_view(tab));
    GtkTextIter start, end;
    if (!gtk_text_buffer_get_selection_bounds(buffer, &start, &end)) return NULL;
    return gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
}
static GtkWidget *shown_widget(GtkWidget *host)
{
    Tab *tab = resolve(host);
    return tab ? GTK_WIDGET(active_view(tab)) : NULL;
}
static GBytes *selection(GtkWidget *host)
{
    Tab *tab = resolve(host);
    if (!tab) return NULL;
    return tio_crt_mouse_selected_bytes(active_view(tab),
        tio_crt_display_mode(tio_crt_display_get(host)) != TIO_DISPLAY_TEXT);
}
static void paste(GtkWidget *host, guint64 requested, const char *value)
{
    Tab *tab = resolve(host);
    if (!tab || requested != generation(host) || !connected(host)) return;
    /* Clipboard contents are literal UTF-8, never interpret text escapes. */
    g_autoptr(GBytes) bytes = g_bytes_new(value, strlen(value));
    windows_console_send_bytes(tab, bytes);
}
static void select_all(GtkWidget *host)
{
    Tab *tab = resolve(host); if (!tab) return;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(active_view(tab));
    GtkTextIter start, end; gtk_text_buffer_get_bounds(buffer, &start, &end);
    gtk_text_buffer_select_range(buffer, &start, &end);
}
static void clear(GtkWidget *host)
{ Tab *tab = resolve(host); if (tab) windows_console_clear_clicked(NULL, tab); }
static gboolean paused(GtkWidget *host)
{ return tio_crt_display_paused(tio_crt_display_get(host)); }
static void pause_display(GtkWidget *host, gboolean value)
{ tio_crt_display_pause(tio_crt_display_get(host), value); }
static void status(GtkWidget *host, const char *value)
{ Tab *tab = resolve(host); if (tab) set_status(tab, value); }
static void attach_mouse(GtkWidget *widget, Tab *tab, const TioCrtMouseAdapter *adapter)
{
    if (GTK_IS_TEXT_VIEW(widget)) tio_crt_mouse_attach(widget, tab->page, adapter);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
        attach_mouse(child, tab, adapter);
}
static TioCrtLinesState line_state(GtkWidget *host)
{
    Tab *tab = resolve(host); TioCrtLinesState state = {0};
    if (!tab) return state;
    TioNativeLines lines = tio_native_lines(tab->serial);
    state.supported = lines.supported; state.high = lines.high;
    state.acknowledged = lines.acknowledged;
    if (choice(tab->flow) == 1) state.supported &= ~TIO_LINE_RTS;
    state.connected = tab->connected && lines.connected;
    state.busy = tab->closing || tab->stopping || win_wave_busy(tab) || !tio_native_send_ready(tab->serial);
    return state;
}
static void line_command(GtkWidget *host, guint line, gboolean high)
{
    Tab *tab = resolve(host); if (!tab) return;
    TioCrtLinesState state = line_state(host);
    if (!state.connected || state.busy) return;
    g_autoptr(GError) error = NULL;
    gboolean ok = tio_native_line(tab->serial, line, line == 2 ? TRUE : high, &error);
    if (!ok) set_status(tab, error ? error->message : _("Serial control failed"));
    else set_status(tab, line == 2 ? _("Break queued") : _("Serial control queued"));
}
static void display_create(Tab *tab)
{
    TioCrtDisplay *display = tio_crt_display_attach(tab->page, tab->display_stack, GTK_BOX(tab->workspace.options),
        windows_console_native_translate, snapshot, live, tab);
    tio_crt_display_set_toolbar(display, tab->workspace.toolbar, tab->workspace.clear, tab->workspace.lines);
    TioCrtMouseAdapter adapter = {.translate=windows_console_native_translate,
        .generation=generation, .connected=connected, .enabled=enabled,
        .selection=selection, .text=selected_text, .paste=paste, .select_all=select_all,
        .clear=clear, .paused=paused, .pause=pause_display, .status=status, .active_view=shown_widget};
    /* Only attach once to each view, including when Clear rebuilds frames. */
    for (GtkWidget *child = gtk_widget_get_first_child(GTK_WIDGET(tab->display_stack)); child;
         child = gtk_widget_get_next_sibling(child))
        if (child != tab->live_console) attach_mouse(child, tab, &adapter);
    if (!g_object_get_data(G_OBJECT(tab->view), "wave-mouse")) {
        tio_crt_mouse_attach(GTK_WIDGET(tab->view), tab->page, &adapter);
        g_object_set_data(G_OBJECT(tab->view), "wave-mouse", GINT_TO_POINTER(1));
    }
}
static void timestamps_changed(GtkCheckButton *button, gpointer data)
{ Tab *tab = data; tab->config.timestamps = checked(button); }
void win_wave_display_attach(Tab *tab)
{
    tab->display_mode = tab->config.hex_output ? 1 : 0;
    display_create(tab);
    tio_crt_display_set_mode(tio_crt_display_get(tab->page), tab->display_mode);
    GtkWidget *timestamps = gtk_check_button_new_with_label(_("Timestamps"));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(timestamps), tab->config.timestamps);
    append(tab->workspace.options, timestamps);
    g_signal_connect(timestamps, "toggled", G_CALLBACK(timestamps_changed), tab);
    TioCrtLinesAdapter lines = {.translate=windows_console_native_translate, .state=line_state, .command=line_command};
    tab->line_controls = tio_crt_lines_new(tab->page, &lines);
    append(tab->workspace.options, tab->line_controls);
    tio_crt_lines_keys(tab->page, tab->line_controls);
}
void win_wave_display_detach(Tab *tab) { tio_crt_display_detach(tab->page); }
void win_wave_display_clear(Tab *tab)
{
    tio_crt_display_clear(tio_crt_display_get(tab->page));
}
void win_wave_display_feed(Tab *tab, gboolean received, const guint8 *bytes, gsize length, gint64 arrival_us)
{
    tio_crt_display_feed(tio_crt_display_get(tab->page), received ? TIO_FRAME_RX : TIO_FRAME_TX,
        bytes, length, arrival_us);
}
void win_wave_display_tick(Tab *tab)
{
    tio_crt_display_tick(tio_crt_display_get(tab->page), &tab->config, g_get_monotonic_time());
    if (tab->line_controls) tio_crt_lines_refresh(tab->line_controls);
}
static void mouse_changed(GtkCheckButton *button, gpointer user)
{
    App *app = user; app->settings.crt_mouse = checked(button);
    g_autoptr(GError) error = NULL;
    if (!windows_console_save(app, &error)) {
        GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", error->message);
        gtk_alert_dialog_show(dialog, app->window); g_object_unref(dialog);
    }
}
GtkWidget *win_wave_mouse_preference(App *app)
{
    return tio_crt_mouse_preference(app->settings.crt_mouse, windows_console_native_translate,
        G_CALLBACK(mouse_changed), app);
}
