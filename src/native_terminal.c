/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_terminal.h"
#include <vterm.h>
#define _(s) g_dgettext(NULL, s)
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#endif
struct _TioNativeTerminal {
    VTerm *parser;
    VTermScreen *screen;
    GtkTextView *view;
    GQueue history;
    gsize history_bytes;
    double highlight_scroll, highlight_upper, highlight_page;
    GtkAdjustment *highlight_adjustment;
    gulong adjustment_notify, adjustment_changed, adjustment_scrolled;
    GHashTable *tags;
    TioHighlighter *highlighter;
    GtkTextTagTable *tag_table;
    gulong buffer_handler, removed_handler;
    gboolean paste_probe, bracketed_paste;
    gboolean dirty, alternate, cursor_visible;
    VTermPos cursor;
    int rows, cols;
    TioTerminalOutput output;
    gpointer data;
};
static int damage(VTermRect rect, void *data) { (void)rect; ((TioNativeTerminal *)data)->dirty = TRUE; return 1; }
static int cursor(VTermPos pos, VTermPos old, int visible, void *data)
{
    (void)old; TioNativeTerminal *t = data; t->cursor = pos; t->cursor_visible = visible; t->dirty = TRUE; return 1;
}
static int property(VTermProp prop, VTermValue *value, void *data)
{
    TioNativeTerminal *t = data;
    if (prop == VTERM_PROP_ALTSCREEN) t->alternate = value->boolean;
    if (prop == VTERM_PROP_CURSORVISIBLE) t->cursor_visible = value->boolean;
    t->dirty = TRUE; return 1;
}
static void cell_text(GString *text, const VTermScreenCell *cell)
{
    if (cell->chars[0] == (uint32_t)-1) return;
    if (cell->attrs.conceal) {
        for (int i = 0; i < MAX(1, cell->width); i++) g_string_append_c(text, ' ');
        return;
    }
    if (!cell->chars[0]) { g_string_append_c(text, ' '); return; }
    for (guint i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell->chars[i]; i++)
        if (g_unichar_validate(cell->chars[i])) g_string_append_unichar(text, cell->chars[i]);
}
static int scrollback(int cols, const VTermScreenCell *cells, void *data)
{
    TioNativeTerminal *t = data; GString *line = g_string_new(NULL);
    for (int x = 0; x < cols; x++) cell_text(line, &cells[x]);
    while (line->len && line->str[line->len - 1] == ' ') g_string_truncate(line, line->len - 1);
    g_string_append_c(line, '\n'); t->history_bytes += line->len;
    g_queue_push_tail(&t->history, g_string_free(line, FALSE));
    while (t->history.length > 2000 || t->history_bytes > 512 * 1024) {
        gchar *old = g_queue_pop_head(&t->history); t->history_bytes -= strlen(old); g_free(old);
    }
    t->dirty = TRUE; return 1;
}
static int clear_history(void *data)
{
    TioNativeTerminal *t = data; g_queue_clear_full(&t->history, g_free); t->history_bytes = 0; t->dirty = TRUE; return 1;
}
static void output(const char *bytes, size_t length, void *data)
{
    TioNativeTerminal *t = data;
    if (t->paste_probe) { if (length) t->bracketed_paste = TRUE; return; }
    t->output(bytes, length, t->data);
}
static void tag_removed(GtkTextTagTable *table, GtkTextTag *tag, gpointer data)
{
    (void)table; TioNativeTerminal *t = data;
    GHashTableIter iter; gpointer value;
    g_hash_table_iter_init(&iter, t->tags);
    while (g_hash_table_iter_next(&iter, NULL, &value))
        if (value == tag) g_hash_table_iter_remove(&iter);
    t->dirty = TRUE;
}
static void scroll_changed(GtkAdjustment *adjustment, gpointer data)
{
    TioNativeTerminal *t = data;
    double value = gtk_adjustment_get_value(adjustment), upper = gtk_adjustment_get_upper(adjustment);
    double page = gtk_adjustment_get_page_size(adjustment);
    if (value == t->highlight_scroll && upper == t->highlight_upper && page == t->highlight_page) return;
    t->highlight_scroll = value; t->highlight_upper = upper; t->highlight_page = page;
    /* GTK can publish its new scroll geometry after render() returns. React to
     * actual scrolling/layout too, including manual history inspection. */
    tio_highlighter_reapply(t->highlighter);
}
static void adjustment_changed(GObject *view, GParamSpec *spec, gpointer data)
{
    (void)view; (void)spec; TioNativeTerminal *t = data;
    if (t->highlight_adjustment) {
        g_signal_handler_disconnect(t->highlight_adjustment, t->adjustment_changed);
        g_signal_handler_disconnect(t->highlight_adjustment, t->adjustment_scrolled);
    }
    g_set_object(&t->highlight_adjustment, gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(t->view)));
    if (t->highlight_adjustment) {
        t->adjustment_changed = g_signal_connect(t->highlight_adjustment, "changed", G_CALLBACK(scroll_changed), t);
        t->adjustment_scrolled = g_signal_connect(t->highlight_adjustment, "value-changed", G_CALLBACK(scroll_changed), t);
        scroll_changed(t->highlight_adjustment, t);
    }
}
static void buffer_changed(GObject *view, GParamSpec *pspec, gpointer data)
{
    (void)view; (void)pspec; TioNativeTerminal *t = data;
    if (t->tag_table) g_signal_handler_disconnect(t->tag_table, t->removed_handler);
    g_hash_table_remove_all(t->tags);
    TioHighlighter *source = tio_highlighter_source(t->highlighter);
    g_clear_pointer(&t->highlighter, tio_highlighter_free);
    g_set_object(&t->tag_table, gtk_text_buffer_get_tag_table(gtk_text_view_get_buffer(t->view)));
    t->removed_handler = g_signal_connect(t->tag_table, "tag-removed", G_CALLBACK(tag_removed), t);
    gtk_text_buffer_set_enable_undo(gtk_text_view_get_buffer(t->view), FALSE);
    t->highlighter = tio_highlighter_new_overlay(t->view);
    if (source) tio_highlighter_mirror(source, t->highlighter);
    t->dirty = TRUE;
}
void tio_terminal_set_highlighter(TioNativeTerminal *t, TioHighlighter *source)
{
    tio_highlighter_mirror(source, t->highlighter);
}
TioNativeTerminal *tio_terminal_new(TioTerminalOutput callback, gpointer data)
{
    TioNativeTerminal *t = g_new0(TioNativeTerminal, 1); t->output = callback; t->data = data;
    t->rows = 24; t->cols = 80; t->cursor_visible = TRUE;
    t->parser = vterm_new(t->rows, t->cols); vterm_set_utf8(t->parser, 1);
    vterm_output_set_callback(t->parser, output, t);
    t->screen = vterm_obtain_screen(t->parser); vterm_screen_enable_altscreen(t->screen, 1);
    VTermColor fg, bg; vterm_color_rgb(&fg, 232, 235, 240); vterm_color_rgb(&bg, 15, 17, 20);
    vterm_screen_set_default_colors(t->screen, &fg, &bg);
    static const VTermScreenCallbacks callbacks = {.damage=damage, .movecursor=cursor, .settermprop=property, .sb_pushline=scrollback, .sb_clear=clear_history};
    vterm_screen_set_callbacks(t->screen, &callbacks, t); vterm_screen_reset(t->screen, 1);
    t->view = GTK_TEXT_VIEW(g_object_ref_sink(gtk_text_view_new()));
    gtk_text_view_set_editable(t->view, FALSE); gtk_text_view_set_monospace(t->view, TRUE);
    gtk_text_view_set_wrap_mode(t->view, GTK_WRAP_NONE); gtk_text_view_set_cursor_visible(t->view, FALSE);
    gtk_text_view_set_left_margin(t->view, 8); gtk_text_view_set_right_margin(t->view, 8);
    gtk_text_view_set_top_margin(t->view, 6); gtk_text_view_set_bottom_margin(t->view, 9);
    gtk_text_buffer_set_enable_undo(gtk_text_view_get_buffer(t->view), FALSE);
    gtk_widget_add_css_class(GTK_WIDGET(t->view), "highlight-view");
    t->tags = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    t->buffer_handler = g_signal_connect(t->view, "notify::buffer", G_CALLBACK(buffer_changed), t);
    buffer_changed(NULL, NULL, t);
    t->adjustment_notify = g_signal_connect(t->view, "notify::vadjustment", G_CALLBACK(adjustment_changed), t);
    adjustment_changed(NULL, NULL, t);
    g_object_set_data(G_OBJECT(t->view), "tio-terminal-owner", t);
    return t;
}
GtkTextView *tio_terminal_view(TioNativeTerminal *t) { return t->view; }
void tio_terminal_feed(TioNativeTerminal *t, const guint8 *bytes, gsize length)
{
    vterm_input_write(t->parser, (const char *)bytes, length); vterm_screen_flush_damage(t->screen);
}
static GtkTextTag *cell_tag(TioNativeTerminal *t, VTermScreenCell *cell, gboolean cursor_)
{
    vterm_screen_convert_color_to_rgb(t->screen, &cell->fg); vterm_screen_convert_color_to_rgb(t->screen, &cell->bg);
    VTermColor fg = cell->fg, bg = cell->bg;
    if (cell->attrs.reverse != cursor_) { VTermColor swap = fg; fg = bg; bg = swap; }
    if (cell->attrs.conceal) fg = bg;
    g_autofree gchar *key = g_strdup_printf("%02x%02x%02x-%02x%02x%02x-%u%u%u", fg.rgb.red, fg.rgb.green, fg.rgb.blue,
        bg.rgb.red, bg.rgb.green, bg.rgb.blue, cell->attrs.bold, cell->attrs.italic, cell->attrs.underline);
    GtkTextTag *tag = g_hash_table_lookup(t->tags, key);
    if (!tag && g_hash_table_size(t->tags) >= 1008) {
        /* Reserve sixteen bounded styles so emphasis and cursor survive churn. */
        g_free(key);
        key = g_strdup_printf("fallback-%u%u%u%u", cell->attrs.bold, cell->attrs.italic,
                              !!cell->attrs.underline, cell->attrs.reverse != cursor_);
        vterm_color_rgb(&fg, 232, 235, 240); vterm_color_rgb(&bg, 15, 17, 20);
        if (cell->attrs.reverse != cursor_) { VTermColor swap = fg; fg = bg; bg = swap; }
        tag = g_hash_table_lookup(t->tags, key);
    }
    if (!tag) {
        GdkRGBA foreground = {fg.rgb.red/255.f, fg.rgb.green/255.f, fg.rgb.blue/255.f, 1};
        GdkRGBA background = {bg.rgb.red/255.f, bg.rgb.green/255.f, bg.rgb.blue/255.f, 1};
        tag = gtk_text_buffer_create_tag(gtk_text_view_get_buffer(t->view), NULL,
            "foreground-rgba", &foreground, "background-rgba", &background,
            "weight", cell->attrs.bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL,
            "style", cell->attrs.italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL,
            "underline", cell->attrs.underline ? PANGO_UNDERLINE_SINGLE : PANGO_UNDERLINE_NONE, NULL);
        g_hash_table_insert(t->tags, g_strdup(key), tag);
    }
    return tag;
}
static void flush_run(GtkTextBuffer *buffer, GtkTextIter *end, GString *run, GtkTextTag *tag)
{
    if (!run->len) return;
    if (tag) gtk_text_buffer_insert_with_tags(buffer, end, run->str, (gint)run->len, tag, NULL);
    else gtk_text_buffer_insert(buffer, end, run->str, (gint)run->len);
    g_string_truncate(run, 0);
}
void tio_terminal_render(TioNativeTerminal *t, gboolean follow)
{
    if (!gtk_widget_get_mapped(GTK_WIDGET(t->view))) return;
    /* Both width and height must come from the scrolled viewport, never from
     * the text view's own content allocation, to avoid a resize feedback loop. */
    GtkWidget *parent = gtk_widget_get_parent(GTK_WIDGET(t->view));
    int width = parent ? gtk_widget_get_width(parent) - 20 : gtk_widget_get_width(GTK_WIDGET(t->view)) - 16;
    int height = parent ? gtk_widget_get_height(parent) - 20 : 480;
    if (width <= 0 || height <= 0) return;
    g_autoptr(PangoLayout) layout = gtk_widget_create_pango_layout(GTK_WIDGET(t->view), "M"); int cw, ch;
    pango_layout_get_pixel_size(layout, &cw, &ch);
    int cols = CLAMP(width / MAX(1, cw), 20, 240), rows = CLAMP(height / MAX(1, ch), 5, 150);
    if (cols != t->cols || rows != t->rows) { t->cols = cols; t->rows = rows; vterm_set_size(t->parser, rows, cols); t->dirty = TRUE; }
    GtkAdjustment *current = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(t->view));
    if (current) scroll_changed(current, t);
    if (!t->dirty) return;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(t->view);
    /* A selection remains stable while inspecting; the parser continues running. */
    if (gtk_text_buffer_get_has_selection(buffer) && !follow) return;
    GtkAdjustment *adj = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(t->view));
    double saved = adj ? gtk_adjustment_get_value(adj) : 0.0;
    t->dirty = FALSE;
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    gtk_text_buffer_delete(buffer, &start, &end);
    gtk_text_buffer_get_end_iter(buffer, &end);
    if (!t->alternate) {
        GString *history = g_string_sized_new(t->history_bytes + 1);
        for (GList *l = t->history.head; l; l = l->next) g_string_append(history, l->data);
        if (history->len) gtk_text_buffer_insert(buffer, &end, history->str, (gint)history->len);
        g_string_free(history, TRUE);
    }
    GString *run = g_string_sized_new((gsize)t->cols * 2);
    for (int y = 0; y < t->rows; y++) {
        GtkTextTag *active = NULL;
        for (int x = 0; x < t->cols; x++) {
            VTermScreenCell cell = {0}; if (!vterm_screen_get_cell(t->screen, (VTermPos){y, x}, &cell)) continue;
            if (cell.chars[0] == (uint32_t)-1) continue;
            GtkTextTag *tag = cell_tag(t, &cell, t->cursor_visible && t->cursor.row == y && t->cursor.col == x);
            if (tag != active) { flush_run(buffer, &end, run, active); active = tag; }
            cell_text(run, &cell);
        }
        flush_run(buffer, &end, run, active);
        if (y + 1 < t->rows) gtk_text_buffer_insert(buffer, &end, "\n", 1);
    }
    g_string_free(run, TRUE);
    if (adj) {
        GdkRectangle rect;
        gtk_text_buffer_get_end_iter(buffer, &end);
        gtk_text_view_get_iter_location(t->view, &end, &rect);
        double max_scroll = MAX(0.0, gtk_adjustment_get_upper(adj) - gtk_adjustment_get_page_size(adj));
        gtk_adjustment_set_value(adj, (follow || t->alternate) ? max_scroll : CLAMP(saved, 0.0, max_scroll));
        t->highlight_scroll = gtk_adjustment_get_value(adj);
    }
    tio_highlighter_reapply(t->highlighter);
}
gboolean tio_terminal_key(TioNativeTerminal *t, guint key, GdkModifierType modifiers)
{
    VTermModifier mod = (modifiers&GDK_CONTROL_MASK ? VTERM_MOD_CTRL : 0) |
        (modifiers&GDK_SHIFT_MASK ? VTERM_MOD_SHIFT : 0) | (modifiers&GDK_ALT_MASK ? VTERM_MOD_ALT : 0);
    VTermKey vk = VTERM_KEY_NONE;
    switch(key) {
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: vk=VTERM_KEY_ENTER; break;
    case GDK_KEY_BackSpace: vk=VTERM_KEY_BACKSPACE; break;
    case GDK_KEY_Tab: vk=VTERM_KEY_TAB; break;
    case GDK_KEY_Escape: vk=VTERM_KEY_ESCAPE; break;
    case GDK_KEY_Up: vk=VTERM_KEY_UP; break; case GDK_KEY_Down: vk=VTERM_KEY_DOWN; break;
    case GDK_KEY_Left: vk=VTERM_KEY_LEFT; break; case GDK_KEY_Right: vk=VTERM_KEY_RIGHT; break;
    case GDK_KEY_Home: vk=VTERM_KEY_HOME; break; case GDK_KEY_End: vk=VTERM_KEY_END; break;
    case GDK_KEY_Insert: vk=VTERM_KEY_INS; break; case GDK_KEY_Delete: vk=VTERM_KEY_DEL; break;
    case GDK_KEY_Page_Up: vk=VTERM_KEY_PAGEUP; break; case GDK_KEY_Page_Down: vk=VTERM_KEY_PAGEDOWN; break;
    default: if (key >= GDK_KEY_F1 && key <= GDK_KEY_F12) vk=VTERM_KEY_FUNCTION(key-GDK_KEY_F1+1); break;
    }
    if (vk != VTERM_KEY_NONE) { vterm_keyboard_key(t->parser, vk, mod); return TRUE; }
    gunichar c = gdk_keyval_to_unicode(key);
    if (c && !(modifiers & (GDK_META_MASK | GDK_SUPER_MASK))) { vterm_keyboard_unichar(t->parser, c, mod); return TRUE; }
    return FALSE;
}
static gboolean paste_valid(const char *text)
{
    if (!text || !g_utf8_validate(text, -1, NULL)) return FALSE;
    for (const char *p = text; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (g_unichar_iscntrl(c) && c != '\t' && c != '\n' && c != '\r') return FALSE;
    }
    return TRUE;
}
static void paste_send(TioNativeTerminal *t, const char *text, guint64 generation, TioTerminalPasteCheck check)
{
    if (check && !check(generation, t->data)) return;
    vterm_keyboard_start_paste(t->parser);
    t->output(text, strlen(text), t->data); vterm_keyboard_end_paste(t->parser);
}
typedef struct { GWeakRef view; gchar *text; guint64 generation; TioTerminalPasteCheck check; } PasteRequest;
static void paste_chosen(GObject *dialog, GAsyncResult *result, gpointer data)
{
    PasteRequest *request = data;
    g_autoptr(GObject) view = g_weak_ref_get(&request->view);
    int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(dialog), result, NULL);
    TioNativeTerminal *t = view ? g_object_get_data(view, "tio-terminal-owner") : NULL;
    if (t && choice == 1) paste_send(t, request->text, request->generation, request->check);
    g_weak_ref_clear(&request->view); g_free(request->text); g_free(request);
}
void tio_terminal_paste_checked(TioNativeTerminal *t, const char *text, guint64 generation, TioTerminalPasteCheck check)
{
    if (!paste_valid(text) || (check && !check(generation, t->data))) return;
    t->paste_probe = TRUE; t->bracketed_paste = FALSE;
    vterm_keyboard_start_paste(t->parser); vterm_keyboard_end_paste(t->parser);
    t->paste_probe = FALSE;
    if (!t->bracketed_paste && strpbrk(text, "\r\n")) {
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(t->view));
        if (!GTK_IS_WINDOW(root)) return;
        g_autoptr(GtkAlertDialog) dialog = gtk_alert_dialog_new("%s", _("Paste multiple lines to the terminal?"));
        const char *buttons[] = {_("Cancel"), _("Paste"), NULL};
        gtk_alert_dialog_set_buttons(dialog, buttons);
        gtk_alert_dialog_set_cancel_button(dialog, 0); gtk_alert_dialog_set_default_button(dialog, 0);
        PasteRequest *request = g_new0(PasteRequest, 1);
        g_weak_ref_init(&request->view, t->view); request->text = g_strdup(text);
        request->generation = generation; request->check = check;
        gtk_alert_dialog_choose(dialog, GTK_WINDOW(root), NULL, paste_chosen, request);
        return;
    }
    paste_send(t, text, generation, check);
}
void tio_terminal_paste(TioNativeTerminal *t, const char *text) { tio_terminal_paste_checked(t, text, 0, NULL); }
void tio_terminal_clear(TioNativeTerminal *t) { clear_history(t); vterm_screen_reset(t->screen, 1); t->dirty=TRUE; }
void tio_terminal_free(TioNativeTerminal *t)
{
    if (!t) return;
    g_object_set_data(G_OBJECT(t->view), "tio-terminal-owner", NULL);
    g_signal_handler_disconnect(t->view, t->adjustment_notify);
    if (t->highlight_adjustment) {
        g_signal_handler_disconnect(t->highlight_adjustment, t->adjustment_changed);
        g_signal_handler_disconnect(t->highlight_adjustment, t->adjustment_scrolled);
        g_clear_object(&t->highlight_adjustment);
    }
    g_clear_pointer(&t->highlighter, tio_highlighter_free);
    g_signal_handler_disconnect(t->view, t->buffer_handler);
    g_signal_handler_disconnect(t->tag_table, t->removed_handler);
    g_clear_object(&t->tag_table);
    vterm_free(t->parser); clear_history(t); g_hash_table_unref(t->tags); g_object_unref(t->view); g_free(t);
}
