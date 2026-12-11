/* SPDX-License-Identifier: GPL-3.0-only */
#include "windows_console_private.h"
#include "windows_console_runtime.h"
#include "windows_console_session.h"
#include "windows_console_input.h"
#include "console_search.h"
#include "session_request.h"

void windows_console_apply_font(Tab *tab)
{
    tio_console_font(GTK_WIDGET(tab->view), tab->app->settings.font_size);
}

static void show_search(GtkButton *button, gpointer data);

static void serial_search(Tab *tab, gboolean forward, gboolean reset)
{
    if (!tab->view) return;
    const char *query = gtk_editable_get_text(GTK_EDITABLE(tab->search));
    g_autofree gchar *key = g_strdup_printf("%d:%d:%s", gtk_toggle_button_get_active(tab->search_case), gtk_toggle_button_get_active(tab->search_regex), query);
    if (!tab->searching || (!reset && g_strcmp0(key, tab->search_query_key))) reset = TRUE;
    g_free(tab->search_query_key); tab->search_query_key = g_strdup(key);
    tab->searching = *query != 0;
    if (*query) gtk_check_button_set_active(tab->follow, FALSE);
    tio_console_search(tab->view, query, gtk_toggle_button_get_active(tab->search_case), gtk_toggle_button_get_active(tab->search_regex),
                       forward, reset, tab->search_feedback, GTK_WIDGET(tab->search));
}
static gboolean refresh_serial_search(gpointer data)
{
    Tab *tab = data; tab->search_refresh = 0;
    if (tab->searching) tio_console_search(tab->view,
        gtk_editable_get_text(GTK_EDITABLE(tab->search)), gtk_toggle_button_get_active(tab->search_case), gtk_toggle_button_get_active(tab->search_regex),
        TRUE, TIO_SEARCH_REFRESH, tab->search_feedback, GTK_WIDGET(tab->search));
    return G_SOURCE_REMOVE;
}
void windows_console_serial_search_buffer_changed(GtkTextBuffer *buffer, gpointer data)
{
    (void)buffer; Tab *tab = data;
    if (!tab->closing && tab->searching && !tab->search_refresh)
        tab->search_refresh = g_timeout_add(250, refresh_serial_search, tab);
}
void windows_console_search_next(GtkWidget *widget, gpointer data)
{ (void)widget; serial_search(data, TRUE, FALSE); }
void windows_console_search_previous(GtkWidget *widget, gpointer data)
{ (void)widget; serial_search(data, FALSE, FALSE); }
void windows_console_search_changed(GtkWidget *widget, gpointer data)
{
    (void)widget; Tab *tab = data;
    g_autofree gchar *key = g_strdup_printf("%d:%d:%s", gtk_toggle_button_get_active(tab->search_case), gtk_toggle_button_get_active(tab->search_regex),
        gtk_editable_get_text(GTK_EDITABLE(tab->search)));
    if (g_strcmp0(key, tab->search_query_key)) serial_search(tab, TRUE, TRUE);
}
gboolean windows_console_search_key(GtkEventControllerKey *controller, guint key, guint code,
                           GdkModifierType state, gpointer data)
{
    (void)controller; (void)code; Tab *tab = data;
    if (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter || key == GDK_KEY_F3) {
        serial_search(tab, !(state & GDK_SHIFT_MASK), FALSE); return TRUE;
    }
    if (key == GDK_KEY_Escape) {
        tab->searching = FALSE;
        gtk_search_bar_set_search_mode(tab->search_bar, FALSE);
        g_clear_handle_id(&tab->search_refresh, g_source_remove);
        g_free(tab->search_query_key);
        tab->search_query_key = g_strdup_printf("%d:%d:%s", gtk_toggle_button_get_active(tab->search_case), gtk_toggle_button_get_active(tab->search_regex),
            gtk_editable_get_text(GTK_EDITABLE(tab->search)));
        tio_console_search(tab->view, "", FALSE, FALSE, TRUE, TRUE,
                           tab->search_feedback, GTK_WIDGET(tab->search));
        gtk_widget_grab_focus(GTK_WIDGET(tab->view)); return TRUE;
    }
    return FALSE;
}
static void paste_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(TioSessionRequest) request = data;
    Tab *tab = g_object_get_data(G_OBJECT(request->page), "tab");
    g_autoptr(GError) error = NULL;
    g_autofree gchar *value = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(source), result, &error);
    if (tab && !tab->closing && tab->connected && request->generation == tab->connection_generation && value)
    {
        g_autoptr(GBytes) bytes = g_bytes_new(value, strlen(value));
        windows_console_send_bytes(tab, bytes);
    }
}

static void terminal_text(Tab *tab, const char *value)
{
    g_autoptr(GBytes) bytes = g_bytes_new(value, strlen(value));
    windows_console_send_bytes(tab, bytes);
}
gboolean windows_console_key_pressed(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state, gpointer data)
{
    (void)controller; (void)code; Tab *tab = data;
    if (key == GDK_KEY_F3) { gtk_search_bar_set_search_mode(tab->search_bar, TRUE); serial_search(tab, !(state & GDK_SHIFT_MASK), FALSE); return TRUE; }
    gboolean control = (state & GDK_CONTROL_MASK) != 0;
    if (control && (state & GDK_SHIFT_MASK) && (key == GDK_KEY_f || key == GDK_KEY_F)) {
        show_search(NULL, tab);
        gtk_editable_select_region(GTK_EDITABLE(tab->search), 0, -1); return TRUE;
    }
    gboolean copy_modifier = control && (state & GDK_SHIFT_MASK);
#ifdef __APPLE__
    copy_modifier = copy_modifier || (state & GDK_META_MASK);
#endif
    if (copy_modifier && (key == GDK_KEY_c || key == GDK_KEY_C)) {
        gtk_text_buffer_copy_clipboard(gtk_text_view_get_buffer(tab->view), gtk_widget_get_clipboard(GTK_WIDGET(tab->view))); return TRUE;
    }
    if (copy_modifier && (key == GDK_KEY_v || key == GDK_KEY_V)) {
        if (tab->connected) gdk_clipboard_read_text_async(gtk_widget_get_clipboard(GTK_WIDGET(tab->view)), NULL, paste_done,
            tio_session_request_new(tab->page, tab->connection_generation));
        return TRUE;
    }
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
    if (control && key >= GDK_KEY_a && key <= GDK_KEY_z) { byte = (char)(key - GDK_KEY_a + 1); g_autoptr(GBytes) bytes = g_bytes_new(&byte, 1); windows_console_send_bytes(tab, bytes); return TRUE; }
    if (sequence) { terminal_text(tab, sequence); return TRUE; }
    /* Some native IM contexts leave ordinary keys unhandled. The controller
     * emits key-pressed only after IM filtering, so this cannot double-send a
     * committed character. Keep application shortcuts out of the serial stream. */
    if (!(state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_META_MASK | GDK_SUPER_MASK))) {
        gunichar character = gdk_keyval_to_unicode(key);
        if (character && g_unichar_isprint(character)) {
            char utf8[7] = {0}; g_unichar_to_utf8(character, utf8);
            terminal_text(tab, utf8); return TRUE;
        }
    }
    return FALSE;
}
void windows_console_input_focus_enter(GtkEventControllerFocus *controller, gpointer data)
{
    (void)controller; gtk_im_context_focus_in(GTK_IM_CONTEXT(data));
}
void windows_console_input_focus_leave(GtkEventControllerFocus *controller, gpointer data)
{
    (void)controller; gtk_im_context_focus_out(GTK_IM_CONTEXT(data));
}
void windows_console_committed(GtkIMContext *context, const char *value, gpointer data) { (void)context; terminal_text(data, value); }
gboolean windows_console_scroll_console(GtkEventControllerScroll *controller, double dx, double dy, gpointer data)
{
    (void)dx; Tab *tab = data;
    if (controller && (gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(controller)) & GDK_CONTROL_MASK)) {
        if (dy == 0) return TRUE;
        tab->app->settings.font_size = (guint)CLAMP((gint)tab->app->settings.font_size + (dy < 0 ? 1 : -1), 6, 40);
        for (guint i = 0; i < tab->app->tabs->len; i++) {
            Tab *other = g_ptr_array_index(tab->app->tabs, i);
            windows_console_apply_font(other);
        }
        g_autoptr(GError) error = NULL;
        if (!windows_console_save(tab->app, &error)) set_status(tab, error->message);
        return TRUE;
    }
    if (dy < 0) gtk_check_button_set_active(tab->follow, FALSE);
    return FALSE;
}
static void show_search(GtkButton *button, gpointer data)
{
    (void)button; Tab *tab = data; gtk_search_bar_set_search_mode(tab->search_bar, TRUE);
    gtk_widget_grab_focus(GTK_WIDGET(tab->search));
}
gboolean windows_console_workspace_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state, gpointer data)
{
    (void)controller; (void)code; Tab *tab = data;
    if ((state & GDK_CONTROL_MASK) && (state & GDK_SHIFT_MASK) && (key == GDK_KEY_f || key == GDK_KEY_F)) {
        show_search(NULL, tab); return TRUE;
    }
    if (key == GDK_KEY_F3) { show_search(NULL, tab); serial_search(tab, !(state & GDK_SHIFT_MASK), FALSE); return TRUE; }
    return FALSE;
}
void windows_console_search_mode_changed(GObject *object, GParamSpec *pspec, gpointer data)
{
    (void)object; (void)pspec; Tab *tab = data;
    if (!gtk_search_bar_get_search_mode(tab->search_bar)) windows_console_search_key(NULL, GDK_KEY_Escape, 0, 0, tab);
}
