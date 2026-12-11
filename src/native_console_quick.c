/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_console_private.h"
#include "serial_composer.h"
#include "serial_tools.h"
#include "quick_preset_io.h"
#include "dialog_layout.h"

void tio_native_console_cancel_sends(Tab *tab)
{
    tio_composer_disconnected(tab->page);
    if (tab->closing && tab->quick_window)
        tio_quick_request_cancel(G_OBJECT(tab->quick_window));
    g_clear_handle_id(&tab->quick_send_timer, g_source_remove);
    g_clear_pointer(&tab->quick_pending, g_bytes_unref);
    g_clear_pointer(&tab->sequence_runner, tio_sequence_runner_free);
}
static gboolean quick_due(gpointer data)
{
    Tab *tab = data; tab->quick_send_timer = 0;
    g_autoptr(GError) error = NULL;
    if (!tio_native_send_exclusive(tab->serial, tab->quick_pending, &error)) tio_native_console_set_status(tab, error->message);
    g_clear_pointer(&tab->quick_pending, g_bytes_unref);
    return G_SOURCE_REMOVE;
}
void tio_native_console_quick_clicked(GtkButton *b, gpointer data)
{
    Tab *tab = data; guint i = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "index"));
    if (tio_composer_active(tab->page) || !tab->connected || tab->bridge || !tio_native_send_ready(tab->serial) || tab->quick_send_timer || tio_sequence_runner_active(tab->sequence_runner)) {
        tio_native_console_set_status(tab, _("Stop the current send before starting another")); return;
    }
    g_autoptr(GError) error = NULL;
    g_autoptr(GByteArray) payload = tio_payload_build(tab->config.quick_payloads[i], tab->config.quick_modes[i],
        tab->config.quick_endings[i], tab->config.quick_crcs[i], &error);
    if (!payload) { tio_native_console_set_status(tab, error->message); return; }
    tab->quick_pending = g_bytes_new(payload->data, payload->len);
    if (tab->config.quick_delays[i]) tab->quick_send_timer = g_timeout_add(tab->config.quick_delays[i], quick_due, tab);
    else quick_due(tab);
}
void tio_native_console_quick_cancel(GtkButton *b, gpointer data) { (void)b; Tab *tab = data; gtk_widget_set_visible(GTK_WIDGET(tab->quick_window), FALSE); }
static void history_use(GtkButton *b, gpointer data) { Tab *tab = data; tio_composer_history_load(tab->page, g_object_get_data(G_OBJECT(b), "history-text")); }
static void history_visible(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)spec; Tab *tab = data; if (!gtk_widget_get_visible(GTK_WIDGET(object))) return;
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GPtrArray *history = tab->app->settings.history;
    for (guint i = history->len; i > 0; i--) {
        GtkWidget *button = tio_native_console_button(box, g_ptr_array_index(history, i - 1), G_CALLBACK(history_use), tab);
        g_object_set_data_full(G_OBJECT(button), "history-text", g_strdup(g_ptr_array_index(history, i - 1)), g_free);
        g_object_set_data(G_OBJECT(button), "user-content", GINT_TO_POINTER(TRUE));
        GtkLabel *label = GTK_LABEL(gtk_button_get_child(GTK_BUTTON(button)));
        tio_dialog_wrap(label);
        gtk_label_set_max_width_chars(label, 40);
    }
    GtkWidget *scroll = gtk_scrolled_window_new(); gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 300);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(scroll), 240);
    gtk_scrolled_window_set_max_content_width(GTK_SCROLLED_WINDOW(scroll), 480);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), box); gtk_popover_set_child(GTK_POPOVER(object), scroll);
}
void tio_native_console_setup_history(Tab *tab, GtkMenuButton *menu)
{
    GtkWidget *popover = gtk_popover_new(); gtk_menu_button_set_popover(menu, popover);
    g_signal_connect(popover, "notify::visible", G_CALLBACK(history_visible), tab);
}
gboolean tio_native_console_quick_validate(Tab *tab)
{
    if (!tab->quick_save_button) return TRUE;
    gboolean valid = TRUE;
    for (guint i = 0; i < 4; i++) {
        g_autoptr(GError) error = NULL;
        g_autoptr(GByteArray) payload = tio_payload_build(tio_native_console_entry(tab->quick_text[i]), tio_native_console_choice(tab->quick_mode[i]),
            tio_native_console_choice(tab->quick_ending[i]), tio_native_console_choice(tab->quick_crc[i]), &error);
        GString *preview = g_string_new("");
        if (!payload) { valid = FALSE; g_string_append(preview, error->message); }
        else {
            g_string_append_printf(preview, "%u bytes: ", payload->len);
            for (guint k = 0; k < MIN(payload->len, 128); k++) g_string_append_printf(preview, "%02X ", payload->data[k]);
        }
        gtk_label_set_text(tab->quick_preview[i], preview->str); g_string_free(preview, TRUE);
    }
    gtk_widget_set_sensitive(GTK_WIDGET(tab->quick_save_button), valid); return valid;
}
void tio_native_console_quick_changed(GtkEditable *editable, gpointer data) { (void)editable; tio_native_console_quick_validate(data); }
void tio_native_console_quick_option(GObject *object, GParamSpec *spec, gpointer data) { (void)object; (void)spec; tio_native_console_quick_validate(data); }
void tio_native_console_quick_insert(GtkButton *b, gpointer data)
{
    Tab *tab = data; guint i = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "index"));
    guint k = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "control"));
    const char *escapes[] = {"\\r", "\\n", "\\t", "\\e"}, *hex[] = {" 0D ", " 0A ", " 09 ", " 1B "};
    GtkEditable *editable = GTK_EDITABLE(tab->quick_text[i]); gint position = gtk_editable_get_position(editable);
    const char *value = tio_native_console_choice(tab->quick_mode[i]) ? hex[k] : escapes[k];
    gtk_editable_insert_text(editable, value, -1, &position); gtk_editable_set_position(editable, position);
}
typedef struct {
    GWeakRef page, editor;
    GCancellable *cancel;
    gboolean exporting;
} QuickFileRequest;
static void quick_request_free(QuickFileRequest *request)
{
    g_weak_ref_clear(&request->page);
    g_weak_ref_clear(&request->editor);
    g_object_unref(request->cancel);
    g_free(request);
}
/* Main-context only. Resolve both lifetimes and request identity before any UI access. */
static Tab *quick_request_tab(QuickFileRequest *request)
{
    g_autoptr(GObject) editor = g_weak_ref_get(&request->editor);
    g_autoptr(GObject) page = g_weak_ref_get(&request->page);
    if (!editor || !page || !tio_quick_request_current(editor, request->cancel) ||
        !gtk_widget_get_visible(GTK_WIDGET(editor))) return NULL;
    Tab *tab = g_object_get_data(page, "tab");
    return tab && !tab->closing && G_OBJECT(tab->quick_window) == editor ? tab : NULL;
}
static void quick_io_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    QuickFileRequest *request = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GBytes) bytes = NULL;
    gboolean ok = request->exporting ? tio_quick_preset_write_finish(result, &error) :
        (bytes = tio_quick_preset_read_finish(result, &error)) != NULL;
    Tab *tab = quick_request_tab(request);
    if (tab) {
        TioSessionConfig config;
        tio_session_config_init(&config);
        if (ok && !request->exporting) {
            gsize length = 0;
            const char *contents = g_bytes_get_data(bytes, &length);
            ok = tio_quick_presets_decode(&config, contents ? contents : "", length, &error);
            if (ok) {
                for (guint i = 0; i < 4; i++) {
                    tio_native_console_text(tab->quick_label[i], config.quick_labels[i]);
                    tio_native_console_text(tab->quick_text[i], config.quick_payloads[i]);
                    gtk_drop_down_set_selected(tab->quick_mode[i], config.quick_modes[i]);
                    gtk_drop_down_set_selected(tab->quick_ending[i], config.quick_endings[i]);
                    gtk_drop_down_set_selected(tab->quick_crc[i], config.quick_crcs[i]);
                    gtk_spin_button_set_value(tab->quick_delay[i], config.quick_delays[i]);
                }
            }
        }
        gtk_label_set_text(tab->quick_status, ok ? (request->exporting ?
            _("Button group exported") : _("Button group loaded; Save to apply")) :
            (error ? error->message : _("Operation failed")));
        tio_session_config_clear(&config);
        tio_quick_request_cancel(G_OBJECT(tab->quick_window));
    }
    quick_request_free(request);
}
static void quick_file_done(GObject *source, GAsyncResult *result, gpointer data)
{
    QuickFileRequest *request = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = request->exporting ?
        gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error) :
        gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    Tab *tab = quick_request_tab(request);
    if (!tab || !file) {
        if (tab) {
            /* Dismissal is not a successful operation. Keep the editor usable. */
            gtk_label_set_text(tab->quick_status, error ? error->message : _("Operation failed"));
            tio_quick_request_cancel(G_OBJECT(tab->quick_window));
        }
        quick_request_free(request);
        return;
    }
    if (!request->exporting) {
        tio_quick_preset_read_async(file, request->cancel, quick_io_done, request);
        return;
    }
    TioSessionConfig config;
    tio_session_config_init(&config);
    for (guint i = 0; i < 4; i++) {
        tio_native_console_replace(&config.quick_labels[i], tio_native_console_entry(tab->quick_label[i]));
        tio_native_console_replace(&config.quick_payloads[i], tio_native_console_entry(tab->quick_text[i]));
        config.quick_modes[i] = tio_native_console_choice(tab->quick_mode[i]);
        config.quick_endings[i] = tio_native_console_choice(tab->quick_ending[i]);
        config.quick_crcs[i] = tio_native_console_choice(tab->quick_crc[i]);
        config.quick_delays[i] = gtk_spin_button_get_value_as_int(tab->quick_delay[i]);
    }
    gsize length = 0;
    gchar *encoded = tio_quick_presets_encode(&config, &length);
    g_autoptr(GBytes) bytes = g_bytes_new_take(encoded, length);
    tio_session_config_clear(&config);
    tio_quick_preset_write_async(file, bytes, request->cancel, quick_io_done, request);
}
static void quick_editor_visible(GObject *editor, GParamSpec *spec, gpointer data)
{
    (void)spec; (void)data;
    if (!gtk_widget_get_visible(GTK_WIDGET(editor))) tio_quick_request_cancel(editor);
}
static gboolean quick_editor_close(GtkWindow *editor, gpointer data)
{
    (void)data;
    tio_quick_request_cancel(G_OBJECT(editor));
    return FALSE;
}
static void quick_file(Tab *tab, gboolean exporting)
{
    GObject *editor = G_OBJECT(tab->quick_window);
    if (!g_object_get_data(editor, "tio-quick-preset-watch")) {
        g_signal_connect(editor, "notify::visible", G_CALLBACK(quick_editor_visible), NULL);
        g_signal_connect(editor, "close-request", G_CALLBACK(quick_editor_close), NULL);
        g_object_set_data(editor, "tio-quick-preset-watch", GINT_TO_POINTER(1));
    }
    QuickFileRequest *request = g_new0(QuickFileRequest, 1);
    g_weak_ref_init(&request->page, tab->page);
    g_weak_ref_init(&request->editor, editor);
    request->cancel = tio_quick_request_begin(editor);
    request->exporting = exporting;
    gtk_label_set_text(tab->quick_status, "");
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    if (exporting) {
        gtk_file_dialog_set_initial_name(dialog, "quick-buttons.ini");
        gtk_file_dialog_save(dialog, tab->quick_window, request->cancel, quick_file_done, request);
    } else gtk_file_dialog_open(dialog, tab->quick_window, request->cancel, quick_file_done, request);
}
void tio_native_console_quick_import(GtkButton *b, gpointer data) { (void)b; quick_file(data, FALSE); }
void tio_native_console_quick_export(GtkButton *b, gpointer data) { (void)b; quick_file(data, TRUE); }
void tio_native_console_quick_edit_save(GtkButton *button_, gpointer data)
{
    (void)button_; Tab *tab = data;
    if (!tio_native_console_quick_validate(tab)) return;
    for (guint i = 0; i < 4; i++) {
        tio_native_console_replace(&tab->config.quick_payloads[i], tio_native_console_entry(tab->quick_text[i]));
        tab->config.quick_modes[i] = tio_native_console_choice(tab->quick_mode[i]);
        tio_native_console_replace(&tab->config.quick_labels[i], tio_native_console_entry(tab->quick_label[i]));
        gtk_button_set_label(tab->quick.buttons[i], tab->config.quick_labels[i]);
        tab->config.quick_endings[i] = tio_native_console_choice(tab->quick_ending[i]);
        tab->config.quick_crcs[i] = tio_native_console_choice(tab->quick_crc[i]);
        tab->config.quick_delays[i] = gtk_spin_button_get_value_as_int(tab->quick_delay[i]);
    }
    g_autoptr(GError) error = NULL;
    if (!tio_native_console_save(tab->app, &error)) { tio_native_console_set_status(tab, error->message); return; }
    gtk_widget_set_visible(GTK_WIDGET(tab->quick_window), FALSE);
}
void tio_native_console_quick_edit(GtkButton *button_, gpointer data)
{
    (void)button_; Tab *tab = data;
    tio_quick_request_cancel(G_OBJECT(tab->quick_window));
    for (guint i = 0; i < 4; i++) {
        tio_native_console_text(tab->quick_text[i], tab->config.quick_payloads[i]);
        gtk_drop_down_set_selected(tab->quick_mode[i], tab->config.quick_modes[i]);
        tio_native_console_text(tab->quick_label[i], tab->config.quick_labels[i]);
        gtk_drop_down_set_selected(tab->quick_ending[i], tab->config.quick_endings[i]);
        gtk_drop_down_set_selected(tab->quick_crc[i], tab->config.quick_crcs[i]);
        gtk_spin_button_set_value(tab->quick_delay[i], tab->config.quick_delays[i]);
    }
    if (!gtk_widget_get_realized(GTK_WIDGET(tab->quick_window))) tio_adaptive_window_clamp_min(tab->quick_window);
    gtk_window_present(tab->quick_window);
}
