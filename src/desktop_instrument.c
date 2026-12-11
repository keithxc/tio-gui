/* SPDX-License-Identifier: GPL-3.0-only */
#include "desktop_internal.h"
#include "desktop_instrument.h"
#include "desktop_display.h"
#include "crt_display.h"
#include "crt_mouse.h"
#include "crt_lines.h"
#include "serial_composer.h"
static TioTab *resolve(GtkWidget *host)
{ TioTab *t = g_object_get_data(G_OBJECT(host), "instrument-tab"); return t && !t->close_requested ? t : NULL; }
static const char *translate(const char *id) { return _(id); }
static guint64 generation(GtkWidget *host)
{ TioTab *t = resolve(host); return t ? t->connection_generation + 1 : 0; }
static gboolean connected(GtkWidget *host)
{ TioTab *t = resolve(host); return t && t->child_pid > 0 && t->observed_connected; }
static gboolean enabled(GtkWidget *host)
{ TioTab *t = resolve(host); return t && t->app->settings.crt_mouse; }
static gchar *text(GtkWidget *host)
{
    TioTab *t = resolve(host); if (!t) return NULL;
    GtkTextView *view = desktop_display_active_view(t);
    if (view) {
        GtkTextIter a, b; GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
        return gtk_text_buffer_get_selection_bounds(buffer, &a, &b) ? gtk_text_buffer_get_text(buffer, &a, &b, FALSE) : NULL;
    }
    return vte_terminal_get_text_selected(t->terminal, VTE_FORMAT_TEXT);
}
static GBytes *selection(GtkWidget *host)
{
    TioTab *t = resolve(host); if (!t) return NULL;
    GtkTextView *view = desktop_display_active_view(t);
    if (view) {
        gboolean formatted = tio_crt_display_mode(tio_crt_display_get(host)) != TIO_DISPLAY_TEXT;
        return tio_crt_mouse_selected_bytes(view, formatted);
    }
    g_autofree gchar *value = text(host); return value ? g_bytes_new(value, strlen(value)) : NULL;
}
static GtkWidget *active_view(GtkWidget *host)
{ TioTab *t = resolve(host); if (!t) return NULL;
  GtkTextView *v = desktop_display_active_view(t); return v ? GTK_WIDGET(v) : GTK_WIDGET(t->terminal); }
static void paste(GtkWidget *host, guint64 gen, const char *value)
{
    TioTab *t = resolve(host);
    if (t && connected(host) && gen == generation(host) && !tio_transfer_active(t->transfer) && !t->line_command_timer && !g_object_get_data(G_OBJECT(host), "line-preparing") && !tio_composer_active(host) && !t->quick_send_timer &&
        !tio_sequence_runner_active(t->sequence_runner) && !(t->raw && t->raw->sending))
        vte_terminal_paste_text(t->terminal, value);
}
static void select_all(GtkWidget *host)
{
    TioTab *t = resolve(host); if (!t) return; GtkTextView *v = desktop_display_active_view(t);
    if (!v) { vte_terminal_select_all(t->terminal); return; }
    GtkTextIter a, b; GtkTextBuffer *buffer = gtk_text_view_get_buffer(v);
    gtk_text_buffer_get_bounds(buffer, &a, &b); gtk_text_buffer_select_range(buffer, &a, &b);
}
static void clear(GtkWidget *host)
{
    TioTab *t = resolve(host); if (!t) return;
    on_clear_terminal_clicked(NULL, t);
}
static gboolean paused(GtkWidget *host) { TioTab *t = resolve(host); return t && desktop_display_paused(t); }
static void pause_display(GtkWidget *host, gboolean value) { TioTab *t = resolve(host); if (t) desktop_display_pause(t, value); }
static void status(GtkWidget *host, const char *value) { TioTab *t = resolve(host); if (t) set_status(t, value); }
static TioCrtLinesState state(GtkWidget *host)
{
    TioTab *t = resolve(host);
    return t ? desktop_instrument_line_state(t) : (TioCrtLinesState){0};
}

static void line(GtkWidget *host, guint line, gboolean high)
{
    TioTab *t = resolve(host); if (!t) return;
    TioCrtLinesState s = state(host); if (!s.connected || s.busy) return;
    /* Main controls never inject commands into the interactive terminal. */
    GtkWidget *button = g_object_ref_sink(gtk_button_new());
    const char *id = line == 2 ? "break" : line == 0 ? (high ? "dtr-high" : "dtr-low") : (high ? "rts-high" : "rts-low");
    g_object_set_data(G_OBJECT(button), "line-action", (gpointer)id);
    g_object_set_data(G_OBJECT(button), "instrument-main", GINT_TO_POINTER(TRUE));
    desktop_instrument_line_command(GTK_BUTTON(button), t); g_object_unref(button);
}
void desktop_instrument_lines(TioTab *tab, guint supported, guint high)
{
    /* Legacy callers cannot inject terminal-derived or configured evidence. */
    (void)supported; (void)high;
    desktop_instrument_refresh(tab);
}
static void attach_view(TioTab *tab, GtkWidget *view)
{
    if (!view || g_object_get_data(G_OBJECT(view), "crt-mouse")) return;
    const TioCrtMouseAdapter mouse = {translate, generation, connected, enabled, selection, text, paste, select_all, clear, paused, pause_display, status, {translate, state, line}, active_view, FALSE};
    tio_crt_mouse_attach(view, tab->content, &mouse);
}
void desktop_instrument_refresh(TioTab *tab)
{
    desktop_instrument_lines_tick(tab);
    attach_view(tab, GTK_WIDGET(desktop_display_active_view(tab)));
    if (!connected(tab->content)) {
        g_object_set_data(G_OBJECT(tab->content), "lines-supported", NULL); g_object_set_data(G_OBJECT(tab->content), "lines-high", NULL);
    }
    GtkWidget *row = g_object_get_data(G_OBJECT(tab->content), "instrument-lines"); if (row) tio_crt_lines_refresh(row);
}
static void attach_children(TioTab *tab, GtkWidget *widget)
{
    if (GTK_IS_TEXT_VIEW(widget) || VTE_IS_TERMINAL(widget)) attach_view(tab, widget);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
        attach_children(tab, child);
}
void desktop_instrument_setup(TioTab *tab)
{
    g_object_set_data(G_OBJECT(tab->content), "instrument-tab", tab);
    const TioCrtLinesAdapter lines = {translate, state, line};
    GtkWidget *row = tio_crt_lines_new(tab->content, &lines);
    g_object_set_data(G_OBJECT(tab->content), "instrument-lines", row); gtk_box_append(GTK_BOX(tab->workspace.options), row);
    tio_crt_lines_keys(GTK_WIDGET(tab->terminal_stack), row);
    attach_children(tab, GTK_WIDGET(tab->terminal_stack));
}
