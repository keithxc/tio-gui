/* SPDX-License-Identifier: GPL-3.0-only */
#include "crt_mouse.h"
#include "crt_mouse_bytes.h"

typedef struct {
    GWeakRef host;
    TioCrtMouseAdapter a;
    GtkWidget *popover, *view;
    GtkTextBuffer *buffer;
    GtkEventController *ancestor_keys;
    guint selection_idle, editing;
    gchar *last_text;
    gint last_start, last_end;
    guint64 last_generation;
    guint64 menu_generation;
    guint64 selection_revision, copied_revision;
} Mouse;
typedef struct {
    GWeakRef host;
    TioCrtMouseAdapter a;
    guint64 generation;
    GBytes *bytes;
    gchar *text;
    GFile *file;
    GFileInfo *original;
    GdkClipboard *clipboard;
    gulong clipboard_signal;
    gboolean clipboard_changed;
} Request;
static const char *tr(Mouse *m, const char *id) { return m->a.translate ? m->a.translate(id) : id; }
static const char *request_tr(Request *r, const char *id) { return r->a.translate ? r->a.translate(id) : id; }
static Request *request_new(Mouse *m, GtkWidget *host)
{
    Request *r = g_new0(Request, 1); g_weak_ref_init(&r->host, host);
    r->a = m->a; r->generation = r->a.generation(host); return r;
}
static void request_free(gpointer data)
{
    Request *r = data;
    if (r->clipboard_signal) g_signal_handler_disconnect(r->clipboard, r->clipboard_signal);
    g_clear_object(&r->clipboard); g_clear_object(&r->file); g_clear_object(&r->original);
    g_weak_ref_clear(&r->host); g_clear_pointer(&r->bytes, g_bytes_unref); g_free(r->text); g_free(r);
}
static GtkWidget *request_host(Request *r)
{
    GtkWidget *host = g_weak_ref_get(&r->host);
    if (host && (!r->generation || r->a.generation(host) != r->generation)) g_clear_object(&host);
    return host;
}
gchar *tio_crt_mouse_hex(GBytes *bytes)
{
    gsize n; const guint8 *p = g_bytes_get_data(bytes, &n);
    GString *out = g_string_sized_new(n * 3);
    for (gsize i = 0; i < n; i++) g_string_append_printf(out, i ? " %02X" : "%02X", p[i]);
    return g_string_free(out, FALSE);
}
static void request_status(Request *r, const char *message)
{
    g_autoptr(GtkWidget) host = request_host(r);
    if (host && r->a.status) r->a.status(host, message);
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
static void paste_send(Request *r)
{
    g_autoptr(GtkWidget) host = request_host(r);
    if (host && r->text && *r->text && !r->clipboard_changed && r->a.connected(host))
        r->a.paste(host, r->generation, r->text);
}
static void paste_confirmed(GObject *source, GAsyncResult *result, gpointer data)
{
    Request *r = data;
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL) == 1) paste_send(r);
    request_free(r);
}
static void paste_done(GObject *source, GAsyncResult *result, gpointer data)
{
    Request *r = data; g_autoptr(GError) error = NULL;
    r->text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(source), result, &error);
    g_autoptr(GtkWidget) host = request_host(r);
    if (!host || r->clipboard_changed || !r->a.connected(host)) { request_free(r); return; }
    if (error) request_status(r, error->message);
    else if (!paste_valid(r->text)) request_status(r, request_tr(r, "Clipboard contains unsupported control characters"));
    else if (!r->a.paste_handles_confirmation && strpbrk(r->text, "\r\n")) {
        GtkRoot *root = gtk_widget_get_root(host);
        if (!GTK_IS_WINDOW(root)) { request_free(r); return; }
        g_autoptr(GtkAlertDialog) dialog = gtk_alert_dialog_new("%s", request_tr(r, "Paste multiple lines to the terminal?"));
        const char *buttons[] = {request_tr(r, "Cancel"), request_tr(r, "Paste"), NULL};
        gtk_alert_dialog_set_buttons(dialog, buttons); gtk_alert_dialog_set_cancel_button(dialog, 0);
        gtk_alert_dialog_set_default_button(dialog, 0);
        gtk_alert_dialog_choose(dialog, GTK_WINDOW(root), NULL, paste_confirmed, r); return;
    } else paste_send(r);
    request_free(r);
}
static void clipboard_changed(GdkClipboard *clipboard, gpointer data)
{ (void)clipboard; ((Request *)data)->clipboard_changed = TRUE; }
static void paste_start(Mouse *m, GtkWidget *host)
{
    if (!m->a.connected(host)) return;
    Request *r = request_new(m, host); r->clipboard = g_object_ref(gtk_widget_get_clipboard(m->view));
    r->clipboard_signal = g_signal_connect(r->clipboard, "changed", G_CALLBACK(clipboard_changed), r);
    gdk_clipboard_read_text_async(r->clipboard, NULL, paste_done, r);
}
#include "crt_mouse_io.h"
static void action(GtkButton *button, gpointer data)
{
    Mouse *m = data; g_autoptr(GtkWidget) host = g_weak_ref_get(&m->host);
    if (!host || !m->menu_generation || m->a.generation(host) != m->menu_generation ||
        (m->a.active_view && m->a.active_view(host) != m->view)) return;
    const char *id = g_object_get_data(G_OBJECT(button), "crt-action");
    gtk_popover_popdown(GTK_POPOVER(m->popover));
    if (g_str_equal(id, "paste")) paste_start(m, host);
    else if (g_str_equal(id, "clear")) m->a.clear(host);
    else if (g_str_equal(id, "pause")) m->a.pause(host, !m->a.paused(host));
    else if (g_str_equal(id, "copy")) {
        g_autofree gchar *text = m->a.text(host);
        if (text && *text) gdk_clipboard_set_text(gtk_widget_get_clipboard(m->view), text);
    } else if (g_str_equal(id, "hex")) {
        g_autoptr(GBytes) bytes = m->a.selection(host);
        if (bytes && g_bytes_get_size(bytes)) {
            g_autofree gchar *hex = tio_crt_mouse_hex(bytes);
            gdk_clipboard_set_text(gtk_widget_get_clipboard(m->view), hex);
        }
    } else if (g_str_equal(id, "save")) {
        g_autofree gchar *text = m->a.text(host); if (!text || !*text) return;
        Request *r = request_new(m, host); r->bytes = g_bytes_new(text, strlen(text));
        g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
        gtk_file_dialog_set_title(dialog, tr(m, "Save selection to log snippet…"));
        gtk_file_dialog_set_initial_name(dialog, "selection.txt");
        GtkRoot *root = gtk_widget_get_root(host);
        gtk_file_dialog_save(dialog, GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : NULL, NULL, chosen, r);
    }
}
static void action_for_view(GtkButton *button, gpointer view)
{
    Mouse *m = g_object_get_data(G_OBJECT(view), "crt-mouse");
    if (m) action(button, m);
}
static void item(Mouse *m, GtkWidget *box, const char *label, const char *id, gboolean sensitive)
{
    GtkWidget *b = gtk_button_new_with_label(tr(m, label));
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_sensitive(b, sensitive); gtk_widget_set_halign(b, GTK_ALIGN_FILL);
    g_object_set_data(G_OBJECT(b), "crt-action", (gpointer)id);
    g_signal_connect_object(b, "clicked", G_CALLBACK(action_for_view), m->view, 0); gtk_box_append(GTK_BOX(box), b);
}
static GtkWidget *menu(Mouse *m, GtkWidget *host)
{
    m->menu_generation = m->a.generation(host);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    g_autofree gchar *text = m->a.text(host); g_autoptr(GBytes) bytes = m->a.selection(host);
    gboolean selected = text && *text, exact = bytes && g_bytes_get_size(bytes);
    item(m, box, "Copy", "copy", selected); item(m, box, "Copy as HEX", "hex", exact);
    GdkContentFormats *formats = gdk_clipboard_get_formats(gtk_widget_get_clipboard(m->view));
    item(m, box, "Paste", "paste", m->a.connected(host) && gdk_content_formats_contain_gtype(formats, G_TYPE_STRING));
    item(m, box, "Save selection to log snippet…", "save", selected);
    item(m, box, m->a.paused(host) ? "Resume display" : "Pause display", "pause", TRUE);
    item(m, box, "Clear terminal", "clear", TRUE);
    return box;
}
static void clear_popover(Mouse *m)
{
    GtkWidget *popover = g_steal_pointer(&m->popover);
    if (!popover) return;
    g_object_remove_weak_pointer(G_OBJECT(popover), (gpointer *)&m->popover);
    gtk_widget_unparent(popover);
}
static gboolean popup(Mouse *m, double x, double y)
{
    g_autoptr(GtkWidget) host = g_weak_ref_get(&m->host);
    if (!host || !m->a.generation(host)) return FALSE;
    clear_popover(m);
    m->popover = gtk_popover_new();
    g_object_add_weak_pointer(G_OBJECT(m->popover), (gpointer *)&m->popover);
    gtk_widget_set_parent(m->popover, m->view);
    gtk_popover_set_child(GTK_POPOVER(m->popover), menu(m, host));
    GdkRectangle rect = {(int)x, (int)y, 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(m->popover), &rect); gtk_popover_popup(GTK_POPOVER(m->popover)); return TRUE;
}
static gboolean context_click(gboolean enabled, GdkModifierType modifiers)
{ return !enabled || (modifiers & GDK_SHIFT_MASK); }
static void pressed(GtkGestureClick *gesture, int n, double x, double y, gpointer data)
{
    (void)n; Mouse *m = data;
    if (gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)) != 3) return;
    g_autoptr(GtkWidget) host = g_weak_ref_get(&m->host); if (!host) return;
    GdkModifierType modifiers = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
    if (context_click(m->a.enabled(host), modifiers)) { if (!popup(m, x, y)) return; }
    else paste_start(m, host);
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}
static gboolean auto_copy(gpointer data)
{
    Mouse *m = data; m->selection_idle = 0;
    g_autoptr(GtkWidget) host = g_weak_ref_get(&m->host);
    if (!host) return G_SOURCE_REMOVE;
    if (m->a.active_view && m->a.active_view(host) != m->view) return G_SOURCE_REMOVE;
    if (!m->a.active_view && !gtk_widget_get_mapped(m->view)) return G_SOURCE_REMOVE;
    guint64 gen = m->a.generation(host);
    if (!gen) return G_SOURCE_REMOVE;
    g_autofree gchar *text = m->a.text(host);
    gint start = -1, end = -1;
    if (m->buffer) {
        GtkTextIter a, b;
        if (gtk_text_buffer_get_selection_bounds(m->buffer, &a, &b)) {
            start = gtk_text_iter_get_offset(&a); end = gtk_text_iter_get_offset(&b);
        }
    }
    gboolean changed = gen != m->last_generation || start != m->last_start || end != m->last_end || g_strcmp0(text, m->last_text) ||
        (!m->buffer && m->selection_revision != m->copied_revision);
    m->copied_revision = m->selection_revision;
    m->last_start = start; m->last_end = end; m->last_generation = gen;
    g_free(m->last_text); m->last_text = g_strdup(text);
    if (changed && m->a.enabled(host) && text && *text)
        gdk_clipboard_set_text(gtk_widget_get_clipboard(m->view), text);
    return G_SOURCE_REMOVE;
}
static void selection_changed(gpointer source, gpointer data)
{
    (void)source; Mouse *m = data;
    if (!m->buffer) ++m->selection_revision; /* VTE signal denotes a real range change, even if text repeats. */
    if (!m->editing && !m->selection_idle) m->selection_idle = g_idle_add(auto_copy, m);
}
static void mark_set(GtkTextBuffer *buffer, GtkTextIter *iter, GtkTextMark *mark, gpointer data)
{
    (void)iter;
    if (mark == gtk_text_buffer_get_insert(buffer) || mark == gtk_text_buffer_get_selection_bound(buffer)) selection_changed(buffer, data);
}
static void insert_begin(GtkTextBuffer *b, GtkTextIter *at, gchar *text, gint len, gpointer data)
{ (void)b; (void)at; (void)text; (void)len; ++((Mouse *)data)->editing; }
static void edit_finished(GtkTextBuffer *buffer, Mouse *m)
{
    --m->editing;
    if (!gtk_text_buffer_get_has_selection(buffer)) {
        g_clear_pointer(&m->last_text, g_free); m->last_start = m->last_end = -1;
    }
}
static void insert_end(GtkTextBuffer *b, GtkTextIter *at, gchar *text, gint len, gpointer data)
{ (void)at; (void)text; (void)len; edit_finished(b, data); }
static void delete_begin(GtkTextBuffer *b, GtkTextIter *a, GtkTextIter *z, gpointer data)
{ (void)b; (void)a; (void)z; ++((Mouse *)data)->editing; }
static void delete_end(GtkTextBuffer *b, GtkTextIter *a, GtkTextIter *z, gpointer data)
{ (void)a; (void)z; edit_finished(b, data); }
static void buffer_changed(GObject *view, GParamSpec *spec, gpointer data)
{
    (void)spec; Mouse *m = data;
    if (m->buffer) { g_signal_handlers_disconnect_by_data(m->buffer, m); g_clear_object(&m->buffer); }
    m->buffer = g_object_ref(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)));
    g_signal_connect(m->buffer, "mark-set", G_CALLBACK(mark_set), m);
    g_signal_connect(m->buffer, "insert-text", G_CALLBACK(insert_begin), m);
    g_signal_connect_after(m->buffer, "insert-text", G_CALLBACK(insert_end), m);
    g_signal_connect(m->buffer, "delete-range", G_CALLBACK(delete_begin), m);
    g_signal_connect_after(m->buffer, "delete-range", G_CALLBACK(delete_end), m);
    g_clear_pointer(&m->last_text, g_free); m->last_start = m->last_end = -1;
}
static gboolean key(GtkEventControllerKey *c, guint keyval, guint code, GdkModifierType state, gpointer data)
{
    (void)c; (void)code;
    if (keyval == GDK_KEY_Menu || (keyval == GDK_KEY_F10 && (state & GDK_SHIFT_MASK))) return popup(data, 12, 12);
    return FALSE;
}
static gboolean ancestor_key(GtkEventControllerKey *controller, guint keyval, guint code, GdkModifierType state, gpointer view)
{
    Mouse *m = g_object_get_data(G_OBJECT(view), "crt-mouse");
    GtkRoot *root = gtk_widget_get_root(view);
    GtkWidget *focus = root ? gtk_root_get_focus(root) : NULL;
    if (!m || !focus || (focus != view && !gtk_widget_is_ancestor(focus, view))) return FALSE;
    return key(controller, keyval, code, state, m);
}
static void unrealized(GtkWidget *widget, gpointer data)
{
    (void)widget; Mouse *m = data;
    clear_popover(m);
}
static void mouse_free(gpointer data)
{
    Mouse *m = data; clear_popover(m);
    g_autoptr(GtkWidget) host = g_weak_ref_get(&m->host);
    if (host && m->ancestor_keys && gtk_event_controller_get_widget(m->ancestor_keys) == host)
        gtk_widget_remove_controller(host, m->ancestor_keys);
    g_clear_object(&m->ancestor_keys);
    g_clear_handle_id(&m->selection_idle, g_source_remove);
    if (m->buffer) g_signal_handlers_disconnect_by_data(m->buffer, m);
    g_clear_object(&m->buffer); g_free(m->last_text); g_weak_ref_clear(&m->host); g_free(m);
}
void tio_crt_mouse_attach(GtkWidget *view, GtkWidget *host, const TioCrtMouseAdapter *a)
{
    g_return_if_fail(!g_object_get_data(G_OBJECT(view), "crt-mouse"));
    Mouse *m = g_new0(Mouse, 1); m->a = *a; m->view = view; g_weak_ref_init(&m->host, host);
    g_object_set_data_full(G_OBJECT(view), "crt-mouse", m, mouse_free);
    g_signal_connect(view, "unrealize", G_CALLBACK(unrealized), m);
    if (GTK_IS_TEXT_VIEW(view)) {
        buffer_changed(G_OBJECT(view), NULL, m);
        g_signal_connect(view, "notify::buffer", G_CALLBACK(buffer_changed), m);
    } else if (g_signal_lookup("selection-changed", G_OBJECT_TYPE(view)))
        g_signal_connect(view, "selection-changed", G_CALLBACK(selection_changed), m);
    GtkGesture *click = gtk_gesture_click_new(); gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    g_signal_connect(click, "pressed", G_CALLBACK(pressed), m); gtk_widget_add_controller(view, GTK_EVENT_CONTROLLER(click));
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(key), m); gtk_widget_add_controller(view, keys);
    if (host != view) {
        /* Capture on the ancestor before native/VTE terminal key handlers can
         * turn Shift-F10 into serial input. Only the focused console responds. */
        m->ancestor_keys = gtk_event_controller_key_new(); g_object_ref(m->ancestor_keys);
        gtk_event_controller_set_propagation_phase(m->ancestor_keys, GTK_PHASE_CAPTURE);
        g_signal_connect_object(m->ancestor_keys, "key-pressed", G_CALLBACK(ancestor_key), view, 0);
        gtk_widget_add_controller(host, m->ancestor_keys);
    }
}
GtkWidget *tio_crt_mouse_preference(gboolean active, const char *(*translate)(const char *), GCallback toggled, gpointer data)
{
    GtkWidget *b = gtk_check_button_new_with_label(translate("CRT mouse: select to copy, right-click to paste"));
    for (GtkWidget *c = gtk_widget_get_first_child(b); c; c = gtk_widget_get_next_sibling(c)) {
        if (GTK_IS_LABEL(c)) {
            gtk_label_set_wrap(GTK_LABEL(c), TRUE);
            gtk_label_set_wrap_mode(GTK_LABEL(c), PANGO_WRAP_WORD_CHAR);
            gtk_label_set_max_width_chars(GTK_LABEL(c), 28);
            gtk_label_set_xalign(GTK_LABEL(c), 0.0f);
        }
    }
    gtk_check_button_set_active(GTK_CHECK_BUTTON(b), active);
    g_signal_connect(b, "toggled", toggled, data); return b;
}
