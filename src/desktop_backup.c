/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"
#include "workspace_profile_ui.h"
#include "log_rotation_controls.h"

static gboolean portable_apply(const TioSettings *candidate, gpointer data, GError **error)
{
    TioApp *app = data;
    if (app->close_dialog_pending || app->close_capture_timer) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Finish closing sessions before importing settings")); return FALSE;
    }
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *tab = app->tabs->pdata[i];
        if (tab->child_pid > 0 || tab->spawn_pending || tab->log_closing || tab->close_requested || tio_transfer_active(tab->transfer) || !tio_capture_finished(tab->capture)) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Disconnect all sessions before importing settings")); return FALSE;
        }
    }
    TioSettings loaded; tio_settings_init(&loaded);
    if (!tio_workspace_profile_copy(&loaded, candidate, error) || !tio_settings_save(&loaded, error)) {
        tio_settings_clear(&loaded); return FALSE;
    }
    tio_settings_clear(&app->settings); app->settings = loaded;
    guint desired = MAX(1u, app->settings.tab_configs->len);
    while (app->tabs->len < desired) tio_app_add_tab(app);
    while (app->tabs->len > desired) tio_app_finish_close_tab(app, app->tabs->pdata[app->tabs->len - 1]);
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *tab = app->tabs->pdata[i];
        if (tab->sequence_window) gtk_window_destroy(GTK_WINDOW(tab->sequence_window));
        const TioSessionConfig *config = i < app->settings.tab_configs->len ? app->settings.tab_configs->pdata[i] : &app->settings.defaults;
        tio_session_config_copy(&tab->config, config); apply_session_config(tab, &tab->config);
        tio_highlighter_rules(tab->highlighter, app->settings.highlight_rules, NULL);
        tio_log_rotation_controls_sync(g_object_get_data(G_OBJECT(tab->content), "log-rotation-controls"));
        update_quick_buttons(tab); refresh_profile_ui(tab); refresh_history_ui(tab);
    }
    if (app->active) set_status(app->active, _("Portable workspace imported")); return TRUE;
}
static void portable_workspace_clicked(GtkButton *button, gpointer data)
{
    TioApp *app = data;
    if (!app->active) return;
    gboolean exporting = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "workspace-export"));
    if (!exporting) {
        for (guint i = 0; i < app->tabs->len; ++i) {
            TioTab *tab = app->tabs->pdata[i];
            if (tab->child_pid > 0 || tab->spawn_pending || tab->log_closing || tab->close_requested || tio_transfer_active(tab->transfer) || !tio_capture_finished(tab->capture)) {
                set_status(app->active, _("Disconnect all sessions before importing settings")); return;
            }
        }
    }
    capture_all_settings(app->active); tio_settings_clear_tabs(&app->settings);
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *tab = app->tabs->pdata[i]; capture_session_config(tab, &tab->config);
        tio_settings_add_tab(&app->settings, &tab->config);
    }
    tio_workspace_profile_choose(GTK_WINDOW(app->window), &app->settings, exporting, portable_apply, app);
}
void tio_desktop_workspace_buttons(GtkWidget *box, TioApp *app)
{
    GtkWidget *row = tio_ui_wrap_row(8);
    gtk_box_append(GTK_BOX(box), row);
    const char *labels[] = {_("Export workspace JSON…"), _("Import workspace JSON…")};
    for (guint i = 0; i < G_N_ELEMENTS(labels); ++i) {
        GtkWidget *button = gtk_button_new_with_label(labels[i]);
        gtk_widget_set_hexpand(button, TRUE);
        tio_adaptive_label_configure(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(button))));
        g_object_set_data(G_OBJECT(button), "workspace-export", GINT_TO_POINTER(i == 0));
        g_signal_connect(button, "clicked", G_CALLBACK(portable_workspace_clicked), app);
        gtk_box_append(GTK_BOX(row), button);
    }
}

static void on_export_finished(GObject *source, GAsyncResult *result, gpointer user_data)
{
    g_autoptr(GtkWindow) window = user_data;
    TioApp *app = g_object_get_data(G_OBJECT(window), "tio-gui");
    TioTab *tab = app ? app->active : NULL;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error);
    if (!app || !gtk_widget_get_visible(GTK_WIDGET(window)) || !tab) return;
    if (file == NULL) {
        if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)) {
            set_status(tab, error->message);
        }
        return;
    }

    g_autofree gchar *path = g_file_get_path(file);
    if (path == NULL) {
        set_status(tab, _("Choose a local file for settings export"));
        return;
    }
    capture_all_settings(tab);
    gboolean portable = GPOINTER_TO_INT(g_object_get_data(source, "portable"));
    gboolean saved = portable ? tio_settings_export_portable(&app->settings, path, &error)
                              : tio_settings_save_to_file(&app->settings, path, &error);
    if (!saved) {
        set_status(tab, error->message);
        return;
    }
    set_status(tab, _("Settings exported"));
}

void on_export_settings_clicked(GtkButton *button, gpointer user_data)
{

    TioApp *app = user_data;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gboolean portable = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "portable"));
    g_object_set_data(G_OBJECT(dialog), "portable", GINT_TO_POINTER(portable));
    gtk_file_dialog_set_title(dialog, portable ? _("Export portable settings") : _("Export settings"));
    gtk_file_dialog_set_initial_name(dialog, "tio-gui-settings.ini");
    gtk_file_dialog_save(dialog,
                         GTK_WINDOW(app->window),
                         NULL,
                         on_export_finished,
                         g_object_ref(app->window));
    g_object_unref(dialog);
}

static void apply_imported_settings(TioTab *tab)
{
    tio_highlighter_rules(tab->highlighter, tab->app->settings.highlight_rules, NULL);
    /* An imported file replaces the defaults; the open session adopts them. */
    tio_session_config_copy(&tab->config, &tab->app->settings.defaults);
    apply_session_config(tab, &tab->config);
    update_quick_buttons(tab);
    refresh_profile_ui(tab);
    refresh_history_ui(tab);
    refresh_devices(tab);
}

static void on_import_finished(GObject *source, GAsyncResult *result, gpointer user_data)
{
    g_autoptr(GtkWindow) window = user_data;
    TioApp *app = g_object_get_data(G_OBJECT(window), "tio-gui");
    TioTab *tab = app ? app->active : NULL;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    if (!app || !gtk_widget_get_visible(GTK_WIDGET(window)) || !tab) return;
    if (file == NULL) {
        if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)) {
            set_status(tab, error->message);
        }
        return;
    }

    g_autofree gchar *path = g_file_get_path(file);
    if (path == NULL) {
        set_status(tab, _("Choose a local settings file"));
        return;
    }

    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *other = g_ptr_array_index(app->tabs, i);
        if (other->child_pid > 0 || other->spawn_pending || other->log_closing || other->close_requested || tio_transfer_active(other->transfer) || !tio_capture_finished(other->capture)) { set_status(tab, _("Disconnect all sessions before importing settings")); return; }
    }
    TioSettings imported;
    tio_settings_init(&imported);
    if (!tio_settings_load_from_file(&imported, path, &error)) {
        tio_settings_clear(&imported);
        set_status(tab, error->message);
        return;
    }
    g_autoptr(GtkTextBuffer) rule_buffer = gtk_text_buffer_new(NULL);
    TioHighlighter *rule_check = tio_highlighter_new(rule_buffer);
    gboolean rules_valid = tio_highlighter_rules(rule_check, imported.highlight_rules, &error);
    tio_highlighter_free(rule_check);
    if (!rules_valid) {
        tio_settings_clear(&imported); set_status(tab, error->message); return;
    }
    /* Commit before replacing the visible settings. A damaged store or a
       competing writer must leave the current workspace available to export. */
    if (!tio_settings_save(&imported, &error)) {
        tio_settings_clear(&imported);
        set_status(tab, error->message);
        return;
    }
    tio_settings_clear(&tab->app->settings);
    tab->app->settings = imported;
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *other = g_ptr_array_index(app->tabs, i);
        if (other->sequence_window) gtk_window_destroy(GTK_WINDOW(other->sequence_window));
        apply_imported_settings(other);
    }
    /* Set window-level controls once, after every session has adopted the
       import. Suppress preference callbacks while restoring the saved rows. */
    gboolean retranslating = app->retranslating;
    app->retranslating = TRUE;
    apply_theme(app->settings.theme);
    apply_console_fonts(app);
    gtk_drop_down_set_selected(app->theme_dropdown,
                              value_index(theme_values, app->settings.theme, 0));
    gtk_drop_down_set_selected(app->language_dropdown,
                              value_index(language_values, app->settings.language, 0));
    gtk_check_button_set_active(app->show_all_ttys_check, app->settings.show_all_ttys);
    gtk_check_button_set_active(app->restore_tabs_check, app->settings.restore_tabs);
    gtk_check_button_set_active(app->crt_mouse_check, app->settings.crt_mouse);
    gtk_spin_button_set_value(app->log_warning_spin, app->settings.log_warning_mb);
    if (apply_language(app->settings.language)) retranslate_ui(tab);
    app->retranslating = retranslating;
    set_status(tab, _("Settings imported"));
}

void on_import_settings_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioApp *app = user_data;
    TioTab *tab = app->active;
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *other = g_ptr_array_index(app->tabs, i);
        if (other->child_pid > 0 || other->spawn_pending || other->log_closing || other->close_requested || tio_transfer_active(other->transfer) || !tio_capture_finished(other->capture)) { set_status(tab, _("Disconnect all sessions before importing settings")); return; }
    }
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, _("Import settings"));
    gtk_file_dialog_open(dialog,
                         GTK_WINDOW(tab->app->window),
                         NULL,
                         on_import_finished,
                         g_object_ref(app->window));
    g_object_unref(dialog);
}

static void on_log_directory_finished(GObject *source,
                                      GAsyncResult *result,
                                      gpointer user_data)
{
    g_autoptr(TabRequest) request = user_data;
    g_autoptr(GtkWindow) window = g_weak_ref_get(&request->window);
    TioTab *tab = tab_request_resolve(request, window);
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) folder =
        gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result, &error);
    if (!tab) return;
    if (folder == NULL) {
        if (!g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)) {
            set_status(tab, error->message);
        }
        return;
    }
    g_autofree gchar *path = g_file_get_path(folder);
    if (path == NULL) {
        set_status(tab, _("Choose a local log directory"));
        return;
    }
    gtk_editable_set_text(GTK_EDITABLE(tab->log_directory_entry), path);
    set_status(tab, _("Log directory selected"));
}

void on_choose_log_directory(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioTab *tab = user_data;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, _("Choose log directory"));
    const char *current = gtk_editable_get_text(GTK_EDITABLE(tab->log_directory_entry));
    g_autoptr(GFile) initial = NULL;
    if (current[0] != '\0') {
        initial = g_file_new_for_path(current);
        gtk_file_dialog_set_initial_folder(dialog, initial);
    }
    gtk_file_dialog_select_folder(dialog,
                                  GTK_WINDOW(tab->app->window),
                                  NULL,
                                  on_log_directory_finished,
                                  tab_request_new(tab, NULL));
    g_object_unref(dialog);
}
