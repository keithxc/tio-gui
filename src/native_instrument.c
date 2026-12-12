/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_instrument.h"
#include "native_display.h"
#include "crt_display.h"
#include "native_serial_lines.h"
#include "crt_mouse.h"
#include "crt_lines.h"
#include "serial_composer.h"
static Tab *resolve(GtkWidget *host)
{ Tab *t = g_object_get_data(G_OBJECT(host), "tab"); return t && !t->closing ? t : NULL; }
static const char *translate(const char *id) { return _(id); }
static guint64 generation(GtkWidget *host)
{ Tab *t = resolve(host); return t ? t->connection_generation + 1 : 0; }
static gboolean connected(GtkWidget *host)
{ Tab *t = resolve(host); return t && t->connected && tio_native_send_ready(t->serial); }
static gboolean enabled(GtkWidget *host) { Tab *t = resolve(host); return t && t->app->settings.crt_mouse; }
static gchar *text(GtkWidget *host)
{
    Tab *t = resolve(host); if (!t) return NULL;
    GtkTextView *v = native_display_active_view(t); if (!v) return NULL;
    GtkTextIter a, b; GtkTextBuffer *buffer = gtk_text_view_get_buffer(v);
    return gtk_text_buffer_get_selection_bounds(buffer, &a, &b) ? gtk_text_buffer_get_text(buffer, &a, &b, FALSE) : NULL;
}
static GBytes *selection(GtkWidget *host)
{
    Tab *t = resolve(host); if (!t) return NULL;
    return tio_crt_mouse_selected_bytes(native_display_active_view(t),
        tio_crt_display_mode(tio_crt_display_get(host)) != TIO_DISPLAY_TEXT);
}
static GtkWidget *active_view(GtkWidget *host)
{ Tab *t = resolve(host); return t ? GTK_WIDGET(native_display_active_view(t)) : NULL; }
static void paste(GtkWidget *host, guint64 gen, const char *value)
{ if (gen) tio_native_console_paste_text(host, gen - 1, value); }
static void select_all(GtkWidget *host)
{
    Tab *t = resolve(host); if (!t) return;
    GtkTextView *v = native_display_active_view(t); if (!v) return;
    GtkTextIter a, b; GtkTextBuffer *buffer = gtk_text_view_get_buffer(v);
    gtk_text_buffer_get_bounds(buffer, &a, &b); gtk_text_buffer_select_range(buffer, &a, &b);
}
static void clear(GtkWidget *host) { Tab *t = resolve(host); if (t) tio_native_console_clear_clicked(NULL, t); }
static gboolean paused(GtkWidget *host) { Tab *t = resolve(host); return t && native_display_paused(t); }
static void pause_display(GtkWidget *host, gboolean value) { Tab *t = resolve(host); if (t) native_display_pause(t, value); }
static void status(GtkWidget *host, const char *value) { Tab *t = resolve(host); if (t) tio_native_console_set_status(t, value); }
static TioCrtLinesState state(GtkWidget *host)
{
    Tab *t = resolve(host); TioCrtLinesState result = {0}; if (!t) return result;
    TioNativeLines lines = tio_native_lines(t->serial);
    result.supported = lines.supported; result.high = lines.high; result.acknowledged = lines.acknowledged; result.connected = t->connected && lines.connected;
    result.busy = t->bridge || t->quick_send_timer || tio_sequence_runner_active(t->sequence_runner) || tio_composer_active(host) ||
        !tio_native_send_ready(t->serial);
    return result;
}
static void line(GtkWidget *host, guint line, gboolean high)
{
    Tab *t = resolve(host); if (!t) return;
    TioCrtLinesState s = state(host); if (!s.connected || s.busy) return;
    g_autoptr(GError) error = NULL;
    gboolean ok = tio_native_line(t->serial, line, high, &error);
    tio_native_console_set_status(t, ok ? _("Serial line command queued") : error->message);
}
static void attach_view(Tab *tab, GtkWidget *view)
{
    if (!view || g_object_get_data(G_OBJECT(view), "crt-mouse")) return;
    const TioCrtMouseAdapter mouse = {translate, generation, connected, enabled, selection, text,
        paste, select_all, clear, paused, pause_display, status, {translate, state, line}, active_view, TRUE};
    tio_crt_mouse_attach(view, tab->page, &mouse);
}
void native_instrument_refresh(Tab *tab)
{
    attach_view(tab, GTK_WIDGET(native_display_active_view(tab)));
    GPtrArray *buttons = g_object_get_data(G_OBJECT(tab->page), "instrument-hardware");
    TioCrtLinesState s = state(tab->page);
    tio_capture_lines(tab->capture, s.connected ? s.supported : 0, s.high, s.acknowledged, g_get_monotonic_time());
    for (guint i = 0; buttons && i < buttons->len; i++) {
        GtkWidget *button = g_ptr_array_index(buttons, i);
        guint line_id = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "instrument-line"));
        gtk_widget_set_sensitive(button, s.connected && !s.busy && (line_id == 2 || (s.supported & (1u << line_id))));
    }
    GtkWidget *row = g_object_get_data(G_OBJECT(tab->page), "instrument-lines"); if (row) tio_crt_lines_refresh(row);
}
static void attach_children(Tab *tab, GtkWidget *widget)
{
    if (GTK_IS_TEXT_VIEW(widget)) attach_view(tab, widget);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
        attach_children(tab, child);
}
void native_instrument_setup(Tab *tab)
{
    const TioCrtLinesAdapter lines = {translate, state, line};
    GtkWidget *row = tio_crt_lines_new(tab->page, &lines);
    g_object_set_data(G_OBJECT(tab->page), "instrument-lines", row);
    gtk_box_append(GTK_BOX(tab->workspace.options), row);
    tio_crt_lines_keys(GTK_WIDGET(tab->console_stack), row);
    attach_children(tab, GTK_WIDGET(tab->console_stack));
}

void native_instrument_line_clicked(GtkButton *button, gpointer data)
{
    Tab *tab = data; TioCrtLinesState s = state(tab->page);
    guint action = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "line"));
    if (!s.connected || s.busy) {
        tio_native_console_set_status(tab, _("Stop pending sends before controlling serial lines")); return;
    }
    g_autoptr(GError) error = NULL;
    if (!tio_native_line(tab->serial, action / 2, action % 2, &error)) tio_native_console_set_status(tab, error->message);
    else tio_native_console_set_status(tab, _("Serial line command queued"));
}
void native_instrument_pulse_clicked(GtkButton *button, gpointer data)
{
    Tab *tab = data; TioCrtLinesState s = state(tab->page);
    guint line_id = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "pulse-line"));
    if (!s.connected || s.busy) {
        tio_native_console_set_status(tab, _("Stop pending sends before controlling serial lines")); return;
    }
    g_autoptr(GError) error = NULL;
    if (!tio_native_pulse(tab->serial, line_id, gtk_spin_button_get_value_as_int(tab->pulse_ms), &error)) tio_native_console_set_status(tab, error->message);
    else tio_native_console_set_status(tab, _("Serial line command queued"));
}

void native_instrument_register_line(Tab *tab, GtkWidget *button, guint line_id)
{
    GPtrArray *buttons = g_object_get_data(G_OBJECT(tab->page), "instrument-hardware");
    if (!buttons) {
        buttons = g_ptr_array_new_with_free_func(g_object_unref);
        g_object_set_data_full(G_OBJECT(tab->page), "instrument-hardware", buttons, (GDestroyNotify)g_ptr_array_unref);
    }
    g_object_set_data(G_OBJECT(button), "instrument-line", GUINT_TO_POINTER(line_id));
    g_ptr_array_add(buttons, g_object_ref(button)); gtk_widget_set_sensitive(button, FALSE);
}
