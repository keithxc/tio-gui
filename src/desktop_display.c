/* SPDX-License-Identifier: GPL-3.0-only */
#include "desktop_display.h"
#include "crt_display.h"
#include "ui_language.h"
static gchar *snapshot(gpointer backend, gint *line)
{
    TioTab *tab = backend;
    if (gtk_check_button_get_active(tab->highlight_toggle))
        return tio_crt_display_snapshot_text(tab->highlight_view, line);
    GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tab->terminal));
    glong first = (glong)gtk_adjustment_get_value(a);
    glong columns = CLAMP(vte_terminal_get_column_count(tab->terminal), 1, 4096);
    glong rows = MIN(vte_terminal_get_row_count(tab->terminal), MAX(1, 65536 / columns));
    *line = 0;
    /* Read the visible viewport only. VTE continues consuming its live PTY. */
    return vte_terminal_get_text_range(tab->terminal, first, 0, first + rows - 1,
        columns - 1, NULL, NULL, NULL);
}
/* Search/menu actions may programmatically change the Text preference while
 * a binary/frozen view is active. Keep that selectable surface on screen. */
static void text_option_changed(GtkCheckButton *button, gpointer backend)
{
    (void)button; TioTab *tab = backend;
    GtkTextView *view = tio_crt_display_active_view(tio_crt_display_get(tab->content));
    if (view) gtk_stack_set_visible_child(tab->terminal_stack, gtk_widget_get_parent(GTK_WIDGET(view)));
}
static void live(gpointer backend, guint mode, gboolean bottom)
{
    TioTab *tab = backend;
    gtk_widget_set_sensitive(GTK_WIDGET(tab->highlight_toggle), mode == TIO_DISPLAY_TEXT);
    gtk_toggle_button_set_active(tab->hex_toggle, mode != TIO_DISPLAY_TEXT);
    tab->config.hex_output = mode != TIO_DISPLAY_TEXT;
    gtk_stack_set_visible_child_name(tab->terminal_stack,
        gtk_check_button_get_active(tab->highlight_toggle) ? "highlight" : "terminal");
    if (bottom) {
        tab->follow_output = tab->highlight_follow = TRUE;
        GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tab->terminal));
        gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a));
        GtkWidget *scroll = gtk_widget_get_parent(GTK_WIDGET(tab->highlight_view));
        if (GTK_IS_SCROLLED_WINDOW(scroll)) {
            a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
            gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a));
        }
    }
}
static void committed(VteTerminal *terminal, const gchar *text, guint length, gpointer data)
{
    (void)terminal; TioTab *tab = data;
    /* Native events report wire writes. VTE commit reports PTY submission;
     * line-command prompts are control traffic, not serial payload. */
    if (tab->child_pid > 0 && !tab->line_command_timer) desktop_display_feed(tab, FALSE, (const guint8 *)text, length, g_get_monotonic_time());
}
void desktop_display_attach(TioTab *tab)
{
    if (tio_crt_display_get(tab->content)) return;
    TioCrtDisplay *display = tio_crt_display_attach(tab->content, tab->terminal_stack,
        GTK_BOX(tab->workspace.options), ui_translate, snapshot, live, tab);
    tio_crt_display_set_toolbar(display, tab->workspace.toolbar, tab->workspace.clear, tab->workspace.lines);
    if (tab->config.hex_output) tio_crt_display_set_mode(display, TIO_DISPLAY_HEX);
    gtk_widget_set_visible(GTK_WIDGET(tab->highlight_toggle), TRUE);
    gtk_widget_set_visible(GTK_WIDGET(tab->hex_toggle), FALSE);
    g_signal_connect(tab->terminal, "commit", G_CALLBACK(committed), tab);
    g_signal_connect_after(tab->highlight_toggle, "toggled", G_CALLBACK(text_option_changed), tab);
    desktop_display_tick(tab);
}
void desktop_display_cleanup(TioTab *tab)
{
    g_signal_handlers_disconnect_by_func(tab->highlight_toggle, G_CALLBACK(text_option_changed), tab);
    g_signal_handlers_disconnect_by_func(tab->terminal, G_CALLBACK(committed), tab);
    tio_crt_display_detach(tab->content);
}
void desktop_display_pause(TioTab *tab, gboolean pause) { tio_crt_display_pause(tio_crt_display_get(tab->content), pause); }
gboolean desktop_display_paused(TioTab *tab) { return tio_crt_display_paused(tio_crt_display_get(tab->content)); }
GtkTextView *desktop_display_active_view(TioTab *tab)
{
    GtkTextView *view = tio_crt_display_active_view(tio_crt_display_get(tab->content));
    return view ? view : gtk_check_button_get_active(tab->highlight_toggle) ? tab->highlight_view : NULL;
}
void desktop_display_feed(TioTab *tab, gboolean received, const guint8 *bytes, gsize length, gint64 arrival)
{
    tio_crt_display_feed(tio_crt_display_get(tab->content), received ? TIO_FRAME_RX : TIO_FRAME_TX, bytes, length, arrival);
}
void desktop_display_tick(TioTab *tab)
{
    TioSessionConfig config = tab->config;
    config.timestamps = gtk_check_button_get_active(tab->timestamp_check);
    tio_crt_display_tick(tio_crt_display_get(tab->content), &config, g_get_monotonic_time());
}
