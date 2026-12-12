/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_terminal.h"
#include <string.h>
static void output(const char *bytes, gsize length, gpointer data)
{ (void)bytes; (void)length; (void)data; }
static void spin(void)
{
    gint64 until = g_get_monotonic_time() + 100000;
    while (g_get_monotonic_time() < until) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
}
static gboolean keyword(GtkTextBuffer *buffer, const char *name)
{
    GtkTextTag *tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buffer), name);
    GtkTextIter start; gtk_text_buffer_get_start_iter(buffer, &start);
    return tag && gtk_text_iter_has_tag(&start, tag);
}
static GdkRGBA foreground(GtkTextBuffer *buffer)
{
    GtkTextIter start; gtk_text_buffer_get_start_iter(buffer, &start);
    GSList *tags = gtk_text_iter_get_tags(&start); GdkRGBA color = {0}; gint priority = -1;
    for (GSList *i = tags; i; i = i->next) {
        gboolean set = FALSE; GdkRGBA *rgba = NULL;
        g_object_get(i->data, "foreground-set", &set, "foreground-rgba", &rgba, NULL);
        if (set && rgba && gtk_text_tag_get_priority(i->data) > priority) {
            color = *rgba; priority = gtk_text_tag_get_priority(i->data);
        }
        if (rgba) gdk_rgba_free(rgba);
    }
    g_slist_free(tags); g_assert_cmpint(priority, >=, 0); return color;
}
static void assert_received_keyword(GtkTextView *view, const char *sample)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    const gint64 deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    gboolean applied = FALSE;
    do {
        GtkTextIter a, b; gtk_text_buffer_get_bounds(buffer, &a, &b);
        g_autofree char *text = gtk_text_buffer_get_text(buffer, &a, &b, FALSE);
        const char *match = g_strrstr(text, sample); g_assert_nonnull(match);
        gint offset = (gint)g_utf8_pointer_to_offset(text, match);
        GtkTextTag *tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buffer), "rule:crt");
        applied = tag != NULL;
        for (gint i = 0; applied && i < 5; ++i) {
            gtk_text_buffer_get_iter_at_offset(buffer, &a, offset + i);
            applied = gtk_text_iter_has_tag(&a, tag);
        }
        if (!applied) spin();
    } while (!applied && g_get_monotonic_time() < deadline);
    g_assert_true(applied);
}
static void populated_history_resize(void)
{
    TioNativeTerminal *t = tio_terminal_new(output, NULL);
    GtkTextView *view = tio_terminal_view(t);
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(view));
    gtk_window_set_child(window, scroll); gtk_window_set_default_size(window, 680, 400);
    gtk_window_present(window); spin(); tio_terminal_render(t, TRUE);
    g_autoptr(GString) history = g_string_new(NULL);
    for (guint i = 0; i < 300; ++i) g_string_append_printf(history, "ERROR history-%03u 中文 telemetry\r\n", i);
    tio_terminal_feed(t, (const guint8 *)history->str, history->len); tio_terminal_render(t, FALSE); spin();
    g_autoptr(GtkTextBuffer) source_buffer = gtk_text_buffer_new(NULL);
    TioHighlighter *source = tio_highlighter_new(source_buffer);
    tio_terminal_set_highlighter(t, source);
    g_assert_true(tio_highlighter_rules(source, "[rule:crt]\npattern=ERROR\nmode=literal\nswatch=error\n", NULL));
    GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
    gtk_adjustment_set_value(adjustment, 0); spin();
    const int widths[] = {680, 960, 1280};
    for (guint i = 0; i < G_N_ELEMENTS(widths); ++i) {
        gtk_window_set_default_size(window, widths[i], 400); spin();
        /* Keep inspecting old history while a resize rebuilds the ANSI buffer. */
        tio_terminal_render(t, FALSE); spin(); gtk_adjustment_set_value(adjustment, 0);
        g_autofree char *fresh = g_strdup_printf("ERROR fresh-%u 中文", i);
        g_autofree char *line = g_strconcat(fresh, "\r\n", NULL);
        tio_terminal_feed(t, (const guint8 *)line, strlen(line)); tio_terminal_render(t, FALSE); spin();
        assert_received_keyword(view, fresh); /* Live tail must not depend on the viewport. */
    }
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view); GtkTextIter a, b;
    gtk_text_buffer_get_bounds(buffer, &a, &b);
    g_autofree char *text = gtk_text_buffer_get_text(buffer, &a, &b, FALSE);
    const char *old = strstr(text, "ERROR history-080"); g_assert_nonnull(old);
    gtk_text_buffer_get_iter_at_offset(buffer, &a, (gint)g_utf8_pointer_to_offset(text, old));
    gtk_text_view_scroll_to_iter(view, &a, 0, TRUE, 0, 0); spin();
    /* Adjustment notifications repaint old visible RX without a parser redraw. */
    assert_received_keyword(view, "ERROR history-080");
    g_autoptr(GtkTextBuffer) replacement = gtk_text_buffer_new(NULL);
    gtk_text_view_set_buffer(view, replacement); tio_terminal_render(t, FALSE); spin();
    assert_received_keyword(view, "ERROR fresh-2");
    tio_highlighter_free(source); gtk_window_destroy(window); tio_terminal_free(t);
    g_test_message("Populated native history retains fresh receive tags across three widths, manual scroll and buffer replacement");
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL); gtk_init();
    TioNativeTerminal *t = tio_terminal_new(output, NULL);
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_window_set_default_size(window, 800, 400);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(tio_terminal_view(t)));
    gtk_window_set_child(window, scroll); gtk_window_present(window); spin();
    const char *text = "\033[2J\033[H\033[35mERROR 中文\033[0m";
    tio_terminal_feed(t, (const guint8 *)text, strlen(text)); tio_terminal_render(t, TRUE); spin();
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(tio_terminal_view(t));
    GdkRGBA ansi = foreground(buffer);
    g_assert_null(gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buffer), "error"));
    gint default_tags = gtk_text_tag_table_get_size(gtk_text_buffer_get_tag_table(buffer));
    for (guint i = 0; i < 20; ++i) { tio_terminal_render(t, FALSE); spin(); }
    g_assert_cmpint(gtk_text_tag_table_get_size(gtk_text_buffer_get_tag_table(buffer)), ==, default_tags);
    g_autoptr(GtkTextBuffer) source_buffer = gtk_text_buffer_new(NULL);
    TioHighlighter *source = tio_highlighter_new(source_buffer);
    tio_terminal_set_highlighter(t, source); spin();
    GdkRGBA empty = foreground(buffer); g_assert_true(gdk_rgba_equal(&ansi, &empty));
    const char *rules = "[rule:crt]\npattern=ERROR\nmode=literal\nswatch=error\n";
    g_assert_true(tio_highlighter_rules(source, rules, NULL)); spin();
    g_assert_true(keyword(buffer, "rule:crt"));
    GdkRGBA highlighted = foreground(buffer); g_assert_false(gdk_rgba_equal(&ansi, &highlighted));
    /* Public buffer replacement preserves the live source binding. */
    g_autoptr(GtkTextBuffer) replacement = gtk_text_buffer_new(NULL);
    gtk_text_view_set_buffer(tio_terminal_view(t), replacement); tio_terminal_render(t, FALSE); spin();
    g_assert_true(keyword(replacement, "rule:crt"));
    g_assert_true(tio_highlighter_rules(source, "", NULL)); tio_terminal_render(t, FALSE); spin();
    g_assert_false(keyword(replacement, "rule:crt"));
    GdkRGBA cleared = foreground(replacement); g_assert_true(gdk_rgba_equal(&ansi, &cleared));
    tio_highlighter_free(source); /* The mirror must not retain a dangling source. */
    g_autoptr(GtkTextBuffer) second = gtk_text_buffer_new(NULL);
    gtk_text_view_set_buffer(tio_terminal_view(t), second); tio_terminal_render(t, FALSE); spin();
    GdkRGBA released = foreground(second); g_assert_true(gdk_rgba_equal(&ansi, &released));
    gtk_window_destroy(window); tio_terminal_free(t);
    populated_history_resize();
    g_test_message("Native CRT uses custom keyword spans while default ANSI colors and source/buffer lifetimes remain intact");
    return 0;
}
