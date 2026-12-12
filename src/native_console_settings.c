/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_console_private.h"
#include "crt_mouse.h"
#include "workspace_profile_ui.h"

static void crt_mouse_changed(GtkCheckButton *control, gpointer data)
{
    App *app = data;
    app->settings.crt_mouse = gtk_check_button_get_active(control);
}

#include "serial_tools.h"

void tio_native_console_profile_save(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data; if (!*tio_native_console_entry(tab->profile)) { tio_native_console_set_status(tab, _("Enter a profile name")); return; }
    tio_native_console_snapshot(tab); tio_settings_store_profile(&tab->app->settings, tio_native_console_entry(tab->profile), &tab->config);
    for (guint i = 0; i < tab->app->tabs->len; i++) tio_native_console_profiles_refresh(g_ptr_array_index(tab->app->tabs, i));
    g_autoptr(GError) error = NULL; tio_native_console_set_status(tab, tio_native_console_save(tab->app, &error) ? _("Profile saved") : error->message);
}
void tio_native_console_profile_load(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data; TioProfile *profile = tio_settings_find_profile(&tab->app->settings, tio_native_console_entry(tab->profile));
    if (profile) tio_native_console_new_tab(tab->app, &profile->session); else tio_native_console_set_status(tab, _("Profile not found; enter its saved name"));
}
static void log_selected(GObject *dialog, GAsyncResult *result, gpointer data)
{
    GtkWidget *page = data; Tab *tab = g_object_get_data(G_OBJECT(page), "tab");
    g_autoptr(GFile) file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(dialog), result, NULL);
    if (file && tab && !tab->closing && !tab->serial) {
        g_autofree gchar *path = g_file_get_path(file); tio_native_console_text(tab->log_path, path);
    }
    g_object_unref(page);
}
void tio_native_console_log_choose(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data;
    GtkFileDialog *dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, _("Receive log"));
    gtk_file_dialog_set_initial_name(dialog, "serial.log");
    gtk_file_dialog_save(dialog, tab->app->window, NULL, log_selected, g_object_ref(tab->page)); g_object_unref(dialog);
}
void tio_native_console_profiles_refresh(Tab *tab)
{
    if (!tab->saved_profiles) return;
    GtkStringList *names = gtk_string_list_new(NULL);
    for (guint i = 0; i < tab->app->settings.profiles->len; i++) {
        TioProfile *profile = g_ptr_array_index(tab->app->settings.profiles, i); gtk_string_list_append(names, profile->name);
    }
    gtk_drop_down_set_model(tab->saved_profiles, G_LIST_MODEL(names)); g_object_unref(names);
}
void tio_native_console_profiles_selected(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)spec; Tab *tab = data;
    GtkStringObject *selected = gtk_drop_down_get_selected_item(GTK_DROP_DOWN(object));
    if (selected && tab->profile) tio_native_console_text(tab->profile, gtk_string_object_get_string(selected));
}
void tio_native_console_profile_delete(GtkButton *b, gpointer data)
{
    (void)b; Tab *tab = data; tio_settings_remove_profile(&tab->app->settings, tio_native_console_entry(tab->profile));
    for (guint i = 0; i < tab->app->tabs->len; i++) tio_native_console_profiles_refresh(g_ptr_array_index(tab->app->tabs, i));
    g_autoptr(GError) error = NULL; if (!tio_native_console_save(tab->app, &error)) tio_native_console_set_status(tab, error->message);
}
static void adopt_settings(App *app, TioSettings *loaded)
{
    while (app->tabs->len) {
        guint i = app->tabs->len - 1; Tab *tab = g_ptr_array_index(app->tabs, i);
        gint page = gtk_notebook_page_num(app->notebook, tab->page);
        g_ptr_array_remove_index(app->tabs, i); tio_native_console_tab_free(tab); gtk_notebook_remove_page(app->notebook, page);
    }
    tio_settings_clear(&app->settings); app->settings = *loaded; *loaded = (TioSettings){0};
    tio_native_console_native_language(app->settings.language); tio_native_console_native_theme(app);
    app->translating = TRUE;
    gtk_drop_down_set_selected(app->theme, !g_strcmp0(app->settings.theme, "dark") ? 2 : !g_strcmp0(app->settings.theme, "light") ? 1 : 0);
    gtk_drop_down_set_selected(app->language, native_language_index(app->settings.language));
    gtk_spin_button_set_value(app->font_size, app->settings.font_size);
    gtk_check_button_set_active(app->restore_tabs, app->settings.restore_tabs);
    gtk_check_button_set_active(app->crt_mouse_check, app->settings.crt_mouse);
    for (guint i = 0; i < app->settings.tab_configs->len; i++) tio_native_console_new_tab(app, g_ptr_array_index(app->settings.tab_configs, i));
    if (!app->tabs->len) tio_native_console_new_tab(app, &app->settings.defaults);
    tio_native_console_translate_widgets(GTK_WIDGET(app->window)); app->translating = FALSE;
}
gboolean tio_native_console_import_settings(App *app, const char *path, GError **error)
{
    for (guint i = 0; i < app->tabs->len; i++) {
        Tab *tab = g_ptr_array_index(app->tabs, i);
        if (tab->serial || tab->closing || tab->stopping || tab->log_closing || tio_transfer_active(tab->transfer) || (tab->capture && !tio_capture_finished(tab->capture))) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, "Disconnect all sessions before importing settings"); return FALSE;
        }
    }
    GStatBuf info;
    if (!path || g_stat(path, &info) || info.st_size > 2 * 1024 * 1024) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Choose a settings file up to 2 MiB"); return FALSE;
    }
    TioSettings loaded; tio_settings_init(&loaded);
    if (!tio_settings_load_from_file(&loaded, path, error)) { tio_settings_clear(&loaded); return FALSE; }
    g_autoptr(GtkTextBuffer) validation = gtk_text_buffer_new(NULL);
    TioHighlighter *highlighter = tio_highlighter_new(validation);
    gboolean valid = tio_highlighter_rules(highlighter, loaded.highlight_rules, error); tio_highlighter_free(highlighter);
    if (!valid) { tio_settings_clear(&loaded); return FALSE; }
    loaded.native_tools_version = 1;
    tio_native_console_replace(&loaded.language, native_language_normalize(loaded.language));
    g_autofree gchar *backup = g_strconcat(app->settings_path, ".before-import", NULL);
    /* The newest stored slot may be .bk, and widgets can be newer than either
     * slot. Back up the complete current snapshot as a single importable file. */
    tio_native_console_snapshot_settings(app);
    if (!tio_native_console_ensure_settings_directory(app, error) || !tio_settings_save_to_file(&app->settings, backup, error)) { tio_settings_clear(&loaded); return FALSE; }
    /* Commit before replacing the workspace so a damaged or unwritable store
     * leaves the current tabs intact and reports the import as failed. */
    if (!tio_settings_save_to_store(&loaded, app->settings_path, error)) { tio_settings_clear(&loaded); return FALSE; }
    adopt_settings(app, &loaded); return TRUE;
}

static gboolean portable_apply(const TioSettings *candidate, gpointer data, GError **error)
{
    App *app = data;
    for (guint i = 0; i < app->tabs->len; ++i) {
        Tab *tab = app->tabs->pdata[i];
        if (app->closing || tab->serial || tab->closing || tab->stopping || tab->log_closing || tio_transfer_active(tab->transfer) || (tab->capture && !tio_capture_finished(tab->capture))) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Disconnect all sessions before importing settings")); return FALSE;
        }
    }
    TioSettings loaded; tio_settings_init(&loaded);
    if (!tio_workspace_profile_copy(&loaded, candidate, error)) { tio_settings_clear(&loaded); return FALSE; }
    if (!tio_native_console_ensure_settings_directory(app, error) ||
        !tio_settings_save_to_store(&loaded, app->settings_path, error)) { tio_settings_clear(&loaded); return FALSE; }
    adopt_settings(app, &loaded); return TRUE;
}
static void settings_file_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWindow) window = data; App *app = g_object_get_data(G_OBJECT(window), "tio-gui");
    guint mode = GPOINTER_TO_UINT(g_object_get_data(source, "mode"));
    g_autoptr(GFile) file = mode ? gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, NULL)
        : gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, NULL);
    if (!app || app->closing || !file) return;
    g_autofree gchar *path = g_file_get_path(file); g_autoptr(GError) error = NULL;
    gboolean ok = FALSE;
    if (!mode) ok = tio_native_console_import_settings(app, path, &error);
    else {
        tio_native_console_snapshot_settings(app);
        ok = mode == 2 ? tio_settings_export_portable(&app->settings, path, &error)
            : tio_settings_save_to_file(&app->settings, path, &error);
    }
    if (!ok) {
        g_autoptr(GtkAlertDialog) alert = gtk_alert_dialog_new("%s", error ? error->message : _("Choose a local file"));
        gtk_alert_dialog_show(alert, app->window);
    }
}
static void settings_file(GtkButton *b, gpointer data)
{
    App *app = data; guint mode = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "mode"));
    if (mode >= 3) {
        tio_native_console_snapshot_settings(app);
        tio_workspace_profile_choose(app->window, &app->settings, mode == 3, portable_apply, app); return;
    }
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new(); g_object_set_data(G_OBJECT(dialog), "mode", GUINT_TO_POINTER(mode));
    if (mode) { gtk_file_dialog_set_initial_name(dialog, mode == 2 ? "tio-gui-portable.ini" : "tio-gui.ini"); gtk_file_dialog_save(dialog, app->window, NULL, settings_file_done, g_object_ref(app->window)); }
    else gtk_file_dialog_open(dialog, app->window, NULL, settings_file_done, g_object_ref(app->window));
}
static void font_changed(GtkSpinButton *spin, gpointer data)
{
    App *app = data; if (app->translating) return;
    app->settings.font_size = gtk_spin_button_get_value_as_int(spin);
    for (guint i = 0; i < app->tabs->len; i++) {
        Tab *tab = g_ptr_array_index(app->tabs, i); tio_native_console_font(GTK_WIDGET(tab->view), app->settings.font_size);
        tio_native_console_font(GTK_WIDGET(tio_terminal_view(tab->terminal)), app->settings.font_size);
    }
    g_autoptr(GError) error = NULL; if (!tio_native_console_save(app, &error)) g_warning("%s", error->message);
}
static GtkWidget *tools_card(GtkWidget *box, const char *title)
{
    GtkWidget *label = gtk_label_new(title); gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_widget_add_css_class(label, "settings-section-title"); tio_native_console_append(box, label);
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6); gtk_widget_add_css_class(card, "settings-card"); tio_native_console_append(box, card); return card;
}
void tio_native_console_tools_preferences(GtkWidget *box, App *app)
{
    GtkWidget *card = tools_card(box, _("General")), *r = tio_native_console_row(); tio_native_console_append(card, r);
    GtkWidget *caption = gtk_label_new(_("Font size")); gtk_label_set_xalign(GTK_LABEL(caption), 0); gtk_widget_set_hexpand(caption, TRUE); tio_native_console_append(r, caption);
    app->font_size = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(6, 40, 1)); gtk_spin_button_set_value(app->font_size, app->settings.font_size);
    tio_native_console_append(r, GTK_WIDGET(app->font_size)); g_signal_connect(app->font_size, "value-changed", G_CALLBACK(font_changed), app);
    app->restore_tabs = tio_native_console_check(card, _("Reopen sessions on startup"), app->settings.restore_tabs);
    gtk_widget_set_tooltip_text(GTK_WIDGET(app->restore_tabs), _("Reopen the tabs that were open last time, without connecting"));
    app->crt_mouse_check = GTK_CHECK_BUTTON(tio_crt_mouse_preference(app->settings.crt_mouse,
        native_translate, G_CALLBACK(crt_mouse_changed), app));
    tio_native_console_append(card, GTK_WIDGET(app->crt_mouse_check));
    GtkCheckButton *options[] = {app->restore_tabs, app->crt_mouse_check};
    for (guint i = 0; i < G_N_ELEMENTS(options); i++) {
        for (GtkWidget *child = gtk_widget_get_first_child(GTK_WIDGET(options[i])); child;
             child = gtk_widget_get_next_sibling(child)) {
            if (GTK_IS_LABEL(child)) tio_adaptive_label_configure(GTK_LABEL(child));
        }
    }
    card = tools_card(box, _("Backup")); r = tio_ui_wrap_row(8); tio_native_console_append(card, r);
    GtkWidget *b = tio_native_console_button(r, _("Export settings…"), G_CALLBACK(settings_file), app); g_object_set_data(G_OBJECT(b), "mode", GUINT_TO_POINTER(1));
    gtk_widget_set_hexpand(b, TRUE); gtk_widget_set_hexpand(tio_native_console_button(r, _("Import settings…"), G_CALLBACK(settings_file), app), TRUE);
    b = tio_native_console_button(card, _("Export portable settings…"), G_CALLBACK(settings_file), app); g_object_set_data(G_OBJECT(b), "mode", GUINT_TO_POINTER(2));
    tio_ui_message(b, "i18n-label", "Export portable settings…");
    gtk_widget_set_tooltip_text(b, _("Profiles, buttons and sequences; excludes local paths, device identities and send history"));
    r = tio_ui_wrap_row(8); tio_native_console_append(card, r);
    b = tio_native_console_button(r, _("Export workspace JSON…"), G_CALLBACK(settings_file), app);
    g_object_set_data(G_OBJECT(b), "mode", GUINT_TO_POINTER(3)); gtk_widget_set_hexpand(b, TRUE);
    b = tio_native_console_button(r, _("Import workspace JSON…"), G_CALLBACK(settings_file), app);
    g_object_set_data(G_OBJECT(b), "mode", GUINT_TO_POINTER(4)); gtk_widget_set_hexpand(b, TRUE);

    card = tools_card(box, _("About"));
    g_autofree gchar *version = g_strdup_printf(_("Version %s"), TIO_GUI_VERSION);
    GtkWidget *label = gtk_label_new(version); gtk_label_set_xalign(GTK_LABEL(label), 0); gtk_widget_add_css_class(label, "settings-version");
    g_object_set_data(G_OBJECT(label), "user-content", GINT_TO_POINTER(1)); tio_native_console_append(card, label);
    tio_native_console_tool_hint(card, _("A lightweight, reliable GUI for tio"));
}
/* Window-wide serial tools, matching the Linux Tools menu. */
