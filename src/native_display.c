/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_display.h"
#include "crt_display.h"
static gchar *snapshot(gpointer backend, gint *line)
{
    Tab *tab = backend;
    tio_highlighter_flush(tab->highlighter);
    tio_terminal_render(tab->terminal, FALSE);
    return tio_crt_display_snapshot_text(tio_native_console_checked(tab->highlight_toggle)
        ? tab->view : tio_terminal_view(tab->terminal), line);
}
/* Search/menu actions may programmatically change the Text preference while
 * a binary/frozen view is active. Keep that selectable surface on screen. */
static void text_option_changed(GtkCheckButton *button, gpointer backend)
{
    (void)button; Tab *tab = backend;
    GtkTextView *view = tio_crt_display_active_view(tio_crt_display_get(tab->page));
    if (view) gtk_stack_set_visible_child(tab->console_stack, gtk_widget_get_parent(GTK_WIDGET(view)));
}
static void live(gpointer backend, guint mode, gboolean bottom)
{
    Tab *tab = backend;
    /* Highlight / live terminal remains an independent Text preference. */
    gtk_widget_set_sensitive(GTK_WIDGET(tab->highlight_toggle), mode == TIO_DISPLAY_TEXT);
    gtk_toggle_button_set_active(tab->hex_rx, mode != TIO_DISPLAY_TEXT);
    tab->config.hex_output = mode != TIO_DISPLAY_TEXT;
    gtk_stack_set_visible_child_name(tab->console_stack,
        tio_native_console_checked(tab->highlight_toggle) ? "highlight" : "terminal");
    if (bottom) {
        gtk_check_button_set_active(tab->follow, TRUE);
        tio_highlighter_flush(tab->highlighter);
        tio_terminal_render(tab->terminal, TRUE);
        /* Resume is explicit: reach live bottom even if the old source view
         * had a selection before it was replaced by the frozen snapshot. */
        GtkTextView *view = tio_native_console_checked(tab->highlight_toggle)
            ? tab->view : tio_terminal_view(tab->terminal);
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(view); GtkTextIter end;
        gtk_text_buffer_get_end_iter(buffer, &end);
        GtkTextMark *mark = gtk_text_buffer_get_mark(buffer, "display-resume-bottom");
        if (!mark) mark = gtk_text_buffer_create_mark(buffer, "display-resume-bottom", &end, FALSE);
        else gtk_text_buffer_move_mark(buffer, mark, &end);
        gtk_text_view_scroll_to_mark(view, mark, 0, TRUE, 0, 1);
    }
}
void native_display_attach(Tab *tab)
{
    if (tio_crt_display_get(tab->page)) return;
    TioCrtDisplay *display = tio_crt_display_attach(tab->page, tab->console_stack, GTK_BOX(tab->workspace.options),
        native_translate, snapshot, live, tab);
    tio_crt_display_set_toolbar(display, tab->workspace.toolbar, tab->workspace.clear, tab->workspace.lines);
    if (tab->config.hex_output) tio_crt_display_set_mode(display, TIO_DISPLAY_HEX);
    gtk_widget_set_visible(GTK_WIDGET(tab->highlight_toggle), TRUE);
    gtk_widget_set_visible(GTK_WIDGET(tab->counts), FALSE);
    gtk_widget_set_visible(GTK_WIDGET(tab->hex_rx), FALSE);
    g_signal_connect_after(tab->highlight_toggle, "toggled", G_CALLBACK(text_option_changed), tab);
    native_display_tick(tab);
}
void native_display_cleanup(Tab *tab)
{
    g_signal_handlers_disconnect_by_func(tab->highlight_toggle, G_CALLBACK(text_option_changed), tab);
    tio_crt_display_detach(tab->page);
}
void native_display_pause(Tab *tab, gboolean pause) { tio_crt_display_pause(tio_crt_display_get(tab->page), pause); }
gboolean native_display_paused(Tab *tab) { return tio_crt_display_paused(tio_crt_display_get(tab->page)); }
GtkTextView *native_display_active_view(Tab *tab)
{
    GtkTextView *view = tio_crt_display_active_view(tio_crt_display_get(tab->page));
    return view ? view : tio_native_console_checked(tab->highlight_toggle) ? tab->view : tio_terminal_view(tab->terminal);
}
void native_display_feed(Tab *tab, gboolean received, const guint8 *bytes, gsize length, gint64 arrival)
{
    tio_crt_display_feed(tio_crt_display_get(tab->page), received ? TIO_FRAME_RX : TIO_FRAME_TX, bytes, length, arrival);
}
void native_display_tick(Tab *tab)
{
    TioSessionConfig config = tab->config;
    config.timestamps = tio_native_console_checked(tab->timestamps);
    tio_crt_display_tick(tio_crt_display_get(tab->page), &config, g_get_monotonic_time());
}
