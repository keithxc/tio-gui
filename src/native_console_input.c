/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_display.h"
#include "native_console_private.h"
#include "console_search.h"
#include "session_request.h"
#include "serial_composer.h"

void tio_native_console_serial_search(Tab *tab, gboolean forward, gboolean reset)
{
    if (!native_display_active_view(tab)) return;
    const char *query = gtk_editable_get_text(GTK_EDITABLE(tab->search));
    g_autofree gchar *key = g_strdup_printf("%d:%d:%s", gtk_toggle_button_get_active(tab->search_case), gtk_toggle_button_get_active(tab->search_regex), query);
    if (!tab->searching || (!reset && g_strcmp0(key, tab->search_query_key))) reset = TRUE;
    g_free(tab->search_query_key); tab->search_query_key = g_strdup(key);
    tab->searching = *query != 0;
    if (*query) gtk_check_button_set_active(tab->follow, FALSE);
    tio_console_search(native_display_active_view(tab), query, gtk_toggle_button_get_active(tab->search_case), gtk_toggle_button_get_active(tab->search_regex),
                       forward, reset, tab->search_feedback, GTK_WIDGET(tab->search));
}
static gboolean refresh_serial_search(gpointer data)
{
    Tab *tab = data; tab->search_refresh = 0;
    if (tab->searching) tio_console_search(native_display_active_view(tab),
        gtk_editable_get_text(GTK_EDITABLE(tab->search)), gtk_toggle_button_get_active(tab->search_case), gtk_toggle_button_get_active(tab->search_regex),
        TRUE, TIO_SEARCH_REFRESH, tab->search_feedback, GTK_WIDGET(tab->search));
    return G_SOURCE_REMOVE;
}
void tio_native_console_serial_search_buffer_changed(GtkTextBuffer *buffer, gpointer data)
{
    (void)buffer; Tab *tab = data;
    if (!tab->closing && tab->searching && !tab->search_refresh)
        tab->search_refresh = g_timeout_add(250, refresh_serial_search, tab);
}
void tio_native_console_search_next(GtkWidget *widget, gpointer data)
{ (void)widget; tio_native_console_serial_search(data, TRUE, FALSE); }
void tio_native_console_search_previous(GtkWidget *widget, gpointer data)
{ (void)widget; tio_native_console_serial_search(data, FALSE, FALSE); }
void tio_native_console_search_changed(GtkWidget *widget, gpointer data)
{
    (void)widget; Tab *tab = data;
    g_autofree gchar *key = g_strdup_printf("%d:%d:%s", gtk_toggle_button_get_active(tab->search_case), gtk_toggle_button_get_active(tab->search_regex),
        gtk_editable_get_text(GTK_EDITABLE(tab->search)));
    if (g_strcmp0(key, tab->search_query_key)) tio_native_console_serial_search(tab, TRUE, TRUE);
}
gboolean tio_native_console_search_key(GtkEventControllerKey *controller, guint key, guint code,
                           GdkModifierType state, gpointer data)
{
    (void)controller; (void)code; Tab *tab = data;
    if (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter || key == GDK_KEY_F3) {
        tio_native_console_serial_search(tab, !(state & GDK_SHIFT_MASK), FALSE); return TRUE;
    }
    if (key == GDK_KEY_Escape) {
        tab->searching = FALSE;
        gtk_search_bar_set_search_mode(tab->search_bar, FALSE);
        g_clear_handle_id(&tab->search_refresh, g_source_remove);
        g_free(tab->search_query_key);
        tab->search_query_key = g_strdup_printf("%d:%d:%s", gtk_toggle_button_get_active(tab->search_case), gtk_toggle_button_get_active(tab->search_regex),
            gtk_editable_get_text(GTK_EDITABLE(tab->search)));
        tio_console_search(native_display_active_view(tab), "", FALSE, FALSE, TRUE, TIO_SEARCH_FIRST,
                           tab->search_feedback, GTK_WIDGET(tab->search));
        gtk_widget_grab_focus(GTK_WIDGET(native_display_active_view(tab))); return TRUE;
    }
    return FALSE;
}
static gboolean paste_connection_current(guint64 generation, gpointer data)
{
    Tab *tab = data;
    return !tab->closing && tab->connected && generation == tab->connection_generation &&
        !tab->bridge && !tab->quick_send_timer && !tio_sequence_runner_active(tab->sequence_runner) &&
        !tio_composer_active(tab->page) && tio_native_send_ready(tab->serial);
}
void tio_native_console_paste_text(GtkWidget *page, guint64 generation, const char *text)
{
    Tab *tab = g_object_get_data(G_OBJECT(page), "tab");
    if (text && tab && !tab->closing && tab->connected && generation == tab->connection_generation)
        tio_terminal_paste_checked(tab->terminal, text, generation, paste_connection_current);
}
static void paste_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(TioSessionRequest) request = data;
    g_autofree gchar *value = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(source), result, NULL);
    tio_native_console_paste_text(request->page, request->generation, value);
}

gboolean tio_native_console_key_pressed(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state, gpointer data)
{
    (void)controller; (void)code; Tab *tab = data;
    if (key == GDK_KEY_F3) { tio_native_console_show_search(NULL, tab); tio_native_console_serial_search(tab, !(state & GDK_SHIFT_MASK), FALSE); return TRUE; }
    gboolean control = (state & GDK_CONTROL_MASK) != 0;
    if (control && (state & GDK_SHIFT_MASK) && (key == GDK_KEY_f || key == GDK_KEY_F)) {
        tio_native_console_show_search(NULL, tab);
        gtk_editable_select_region(GTK_EDITABLE(tab->search), 0, -1); return TRUE;
    }
    gboolean copy_modifier = control && (state & GDK_SHIFT_MASK);
#ifdef __APPLE__
    copy_modifier = copy_modifier || (state & GDK_META_MASK);
#endif
    if (copy_modifier && (key == GDK_KEY_c || key == GDK_KEY_C)) {
        GtkTextView *view = native_display_active_view(tab);
        gtk_text_buffer_copy_clipboard(gtk_text_view_get_buffer(view), gtk_widget_get_clipboard(GTK_WIDGET(view))); return TRUE;
    }
    if (copy_modifier && (key == GDK_KEY_v || key == GDK_KEY_V)) {
        if (tab->connected) gdk_clipboard_read_text_async(gtk_widget_get_clipboard(GTK_WIDGET(native_display_active_view(tab))), NULL, paste_done,
            tio_session_request_new(tab->page, tab->connection_generation));
        return TRUE;
    }
    if (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter) gtk_check_button_set_active(tab->follow, TRUE);
    if (!tio_native_console_checked(tab->highlight_toggle)) return tio_terminal_key(tab->terminal, key, state);
    const char *sequence = NULL;
    switch (key) {
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: sequence = "\r"; break;
    case GDK_KEY_BackSpace: sequence = "\177"; break;
    case GDK_KEY_Tab: sequence = "\t"; break;
    case GDK_KEY_Escape: sequence = "\033"; break;
    case GDK_KEY_Up: sequence = "\033[A"; break;
    case GDK_KEY_Down: sequence = "\033[B"; break;
    case GDK_KEY_Right: sequence = "\033[C"; break;
    case GDK_KEY_Left: sequence = "\033[D"; break;
    case GDK_KEY_Home: sequence = "\033[H"; break;
    case GDK_KEY_End: sequence = "\033[F"; break;
    case GDK_KEY_Delete: sequence = "\033[3~"; break;
    default: break;
    }
    char byte;
    guint lower = gdk_keyval_to_lower(key);
    if (control && lower >= GDK_KEY_a && lower <= GDK_KEY_z) { byte = (char)(lower - GDK_KEY_a + 1); g_autoptr(GBytes) bytes = g_bytes_new(&byte, 1); tio_native_console_send_bytes(tab, bytes); return TRUE; }
    if (sequence) { tio_native_console_send_literal(tab, sequence); return TRUE; }
    /* Some native IM contexts leave ordinary keys unhandled. The controller
     * emits key-pressed only after IM filtering, so this cannot double-send a
     * committed character. Keep application shortcuts out of the serial stream. */
    if (!(state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_META_MASK | GDK_SUPER_MASK))) {
        gunichar character = gdk_keyval_to_unicode(key);
        if (character && g_unichar_isprint(character)) {
            char utf8[7] = {0}; g_unichar_to_utf8(character, utf8);
            tio_native_console_send_literal(tab, utf8); return TRUE;
        }
    }
    return FALSE;
}
void tio_native_console_input_focus_enter(GtkEventControllerFocus *controller, gpointer data)
{
    (void)controller; gtk_im_context_focus_in(GTK_IM_CONTEXT(data));
}
void tio_native_console_input_focus_leave(GtkEventControllerFocus *controller, gpointer data)
{
    (void)controller; gtk_im_context_focus_out(GTK_IM_CONTEXT(data));
}
void tio_native_console_committed(GtkIMContext *context, const char *value, gpointer data) { (void)context; tio_native_console_send_literal(data, value); }
gboolean tio_native_console_scroll_console(GtkEventControllerScroll *controller, double dx, double dy, gpointer data)
{
    (void)dx; Tab *tab = data;
    if (controller && (gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(controller)) & GDK_CONTROL_MASK)) {
        if (dy == 0) return TRUE;
        tab->app->settings.font_size = (guint)CLAMP((gint)tab->app->settings.font_size + (dy < 0 ? 1 : -1), 6, 40);
        for (guint i = 0; i < tab->app->tabs->len; i++) {
            Tab *other = g_ptr_array_index(tab->app->tabs, i);
            tio_native_console_font(GTK_WIDGET(other->view), tab->app->settings.font_size);
            tio_native_console_font(GTK_WIDGET(tio_terminal_view(other->terminal)), tab->app->settings.font_size);
        }
        g_autoptr(GError) error = NULL;
        if (!tio_native_console_save(tab->app, &error)) tio_native_console_set_status(tab, error->message);
        return TRUE;
    }
    if (dy < 0) gtk_check_button_set_active(tab->follow, FALSE);
    return FALSE;
}
void tio_native_console_show_search(GtkButton *button, gpointer data)
{
    (void)button; Tab *tab = data; gtk_check_button_set_active(tab->highlight_toggle, TRUE);
    gtk_search_bar_set_search_mode(tab->search_bar, TRUE);
    gtk_widget_grab_focus(GTK_WIDGET(tab->search));
}
void tio_native_console_search_mode_changed(GObject *object, GParamSpec *pspec, gpointer data)
{
    (void)object; (void)pspec; Tab *tab = data;
    if (!gtk_search_bar_get_search_mode(tab->search_bar)) tio_native_console_search_key(NULL, GDK_KEY_Escape, 0, 0, tab);
}
void tio_native_console_terminal_output(const char *data, gsize length, gpointer user)
{
    Tab *tab = user;
    if (tab->closing || !tab->connected) return;
    g_autoptr(GBytes) bytes = g_bytes_new(data, length); tio_native_console_send_bytes(tab, bytes);
}
void tio_native_console_highlight_changed(GtkCheckButton *b, gpointer data)
{
    Tab *tab = data; if (!tab->console_stack) return;
    gtk_stack_set_visible_child_name(tab->console_stack, tio_native_console_checked(b) ? "highlight" : "terminal");
    if (tio_native_console_checked(tab->follow)) tio_native_console_follow_bottom(tab);
    gtk_widget_grab_focus(tio_native_console_checked(b) ? GTK_WIDGET(tab->view) : GTK_WIDGET(tio_terminal_view(tab->terminal)));
}
void tio_native_console_selection_changed(GObject *buffer, GParamSpec *spec, gpointer data)
{
    (void)spec; Tab *tab = data; if (gtk_text_buffer_get_has_selection(GTK_TEXT_BUFFER(buffer))) gtk_check_button_set_active(tab->follow, FALSE);
}
void tio_native_console_setup_terminal_input(Tab *tab, GtkTextView *view)
{
    g_signal_connect(gtk_text_view_get_buffer(view), "notify::has-selection", G_CALLBACK(tio_native_console_selection_changed), tab);
    GtkEventController *keys = gtk_event_controller_key_new(); gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    GtkIMContext *im = gtk_im_multicontext_new(); gtk_im_context_set_client_widget(im, GTK_WIDGET(view));
    gtk_event_controller_key_set_im_context(GTK_EVENT_CONTROLLER_KEY(keys), im);
    g_signal_connect(im, "commit", G_CALLBACK(tio_native_console_committed), tab);
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_object_set_data_full(G_OBJECT(focus), "im-context", g_object_ref(im), g_object_unref);
    g_signal_connect(focus, "enter", G_CALLBACK(tio_native_console_input_focus_enter), im); g_signal_connect(focus, "leave", G_CALLBACK(tio_native_console_input_focus_leave), im);
    gtk_widget_add_controller(GTK_WIDGET(view), focus); g_object_unref(im);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(tio_native_console_key_pressed), tab); gtk_widget_add_controller(GTK_WIDGET(view), keys);
    GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    gtk_event_controller_set_propagation_phase(scroll, GTK_PHASE_CAPTURE); g_signal_connect(scroll, "scroll", G_CALLBACK(tio_native_console_scroll_console), tab);
    gtk_widget_add_controller(gtk_widget_get_parent(GTK_WIDGET(view)), scroll);
}
void tio_native_console_follow_changed(GtkCheckButton *button_, gpointer data)
{
    Tab *tab = data; gtk_widget_set_visible(tab->bottom_button, !tio_native_console_checked(button_));
    if (tio_native_console_checked(button_)) tio_native_console_follow_bottom(tab);
}
void tio_native_console_back_to_bottom(GtkButton *button_, gpointer data)
{
    (void)button_; Tab *tab = data; gtk_check_button_set_active(tab->follow, TRUE); tio_native_console_follow_bottom(tab);
}

void tio_native_console_font(GtkWidget *widget, guint points)
{
    tio_console_font(widget, points);
}
