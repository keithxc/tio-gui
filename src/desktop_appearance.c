/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"
#include "desktop_display.h"
#include "serial_composer.h"
#include "ui_adaptive_metrics.h"

gboolean apply_language(const char *language)
{
    gboolean selected = ui_language_select(language);
    tio_ui_adaptive_metrics_refresh(gdk_display_get_default());
    return selected;
}

/* Replacing one row of a GtkStringList makes GtkDropDown drop its selection,
   so a translated placeholder row has to be spliced with the selection put
   back afterwards. */
static void replace_dropdown_row(GtkDropDown *dropdown, guint position, const char *text)
{
    GListModel *model = gtk_drop_down_get_model(dropdown);
    if (!GTK_IS_STRING_LIST(model)) {
        return;
    }

    guint selected = gtk_drop_down_get_selected(dropdown);
    guint notify = g_signal_lookup("notify", G_OBJECT_TYPE(dropdown));
    GQuark detail = g_quark_from_static_string("selected");
    /* Model replacement is not a user selection: callbacks can overwrite a
       custom filename or move focus while GTK temporarily clears the row. */
    g_signal_handlers_block_matched(dropdown, G_SIGNAL_MATCH_ID | G_SIGNAL_MATCH_DETAIL,
                                   notify, detail, NULL, NULL, NULL);
    const char *rows[] = {text, NULL};
    gtk_string_list_splice(GTK_STRING_LIST(model), position, 1, rows);
    gtk_drop_down_set_selected(dropdown, selected);
    g_signal_handlers_unblock_matched(dropdown, G_SIGNAL_MATCH_ID | G_SIGNAL_MATCH_DETAIL,
                                     notify, detail, NULL, NULL, NULL);
}

/* The shared serial controls retain source IDs when they are created. Group
 * names, commands and their payloads belong to the user and have no IDs. */
static void retranslate_serial_controls(GtkWidget *widget)
{
    if (!widget) return;
    const char *id = g_object_get_data(G_OBJECT(widget), "i18n-tooltip");
    if (id) gtk_widget_set_tooltip_text(widget, ui_translate(id));
    if (g_object_get_data(G_OBJECT(widget), "user-content")) return;
    id = g_object_get_data(G_OBJECT(widget), "i18n-label");
    if (id && GTK_IS_LABEL(widget)) gtk_label_set_text(GTK_LABEL(widget), ui_translate(id));
    else if (id && GTK_IS_BUTTON(widget)) gtk_button_set_label(GTK_BUTTON(widget), ui_translate(id));
    else if (id && GTK_IS_MENU_BUTTON(widget)) gtk_menu_button_set_label(GTK_MENU_BUTTON(widget), ui_translate(id));
    if (GTK_IS_ENTRY(widget)) {
        id = g_object_get_data(G_OBJECT(widget), "i18n-placeholder");
        if (id) gtk_entry_set_placeholder_text(GTK_ENTRY(widget), ui_translate(id));
        return;
    }
    if (GTK_IS_DROP_DOWN(widget)) {
        GListModel *model = gtk_drop_down_get_model(GTK_DROP_DOWN(widget));
        for (guint i = 0; GTK_IS_STRING_LIST(model) && i < g_list_model_get_n_items(model); ++i) {
            gchar key[32];
            g_snprintf(key, sizeof key, "i18n-choice-%u", i);
            id = g_object_get_data(G_OBJECT(widget), key);
            if (id) replace_dropdown_row(GTK_DROP_DOWN(widget), i, ui_translate(id));
        }
        return;
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
        retranslate_serial_controls(child);
}

static void retranslate_tab(TioTab *tab)
{
    gtk_label_set_text(tab->device_label, _("Device"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->app->settings_button), _("Application settings"));
    gtk_label_set_text(tab->app->settings_title_label, _("Settings"));
    gtk_label_set_text(tab->app->appearance_section_label, _("Appearance"));
    gtk_label_set_text(tab->app->general_section_label, _("General"));
    gtk_label_set_text(tab->session_section_label, _("Session"));
    gtk_label_set_text(tab->connection_section_label, _("Connection and logging"));
    gtk_label_set_text(tab->app->backup_section_label, _("Backup"));
    gtk_label_set_text(tab->app->about_section_label, _("About"));
    gtk_label_set_text(tab->app->theme_label, _("Theme"));
    replace_dropdown_row(tab->app->theme_dropdown, 0, _("Follow system"));
    replace_dropdown_row(tab->app->theme_dropdown, 1, _("Light"));
    replace_dropdown_row(tab->app->theme_dropdown, 2, _("Dark"));
    gtk_label_set_text(tab->timestamp_format_label, _("Timestamp format"));
    gtk_label_set_text(tab->timestamp_format_hint,
                       _("Applied when line timestamps are enabled"));
    gtk_label_set_text(tab->log_filename_format_label, _("Log filename"));
    replace_dropdown_row(tab->log_filename_dropdown, 0, _("tio-gui default"));
    replace_dropdown_row(tab->log_filename_dropdown, 1, _("Date first"));
    replace_dropdown_row(tab->log_filename_dropdown, 2, _("Device first"));
    replace_dropdown_row(tab->log_filename_dropdown, 3, _("Custom…"));
    replace_dropdown_row(tab->timestamp_format_dropdown, 0, _("24-hour"));
    replace_dropdown_row(tab->timestamp_format_dropdown, 1, _("Since start"));
    replace_dropdown_row(tab->timestamp_format_dropdown, 2, _("Since previous"));
    replace_dropdown_row(tab->timestamp_format_dropdown, 3, _("ISO 8601"));
    replace_dropdown_row(tab->timestamp_format_dropdown, 4, _("Unix epoch"));
    gtk_button_set_label(tab->app->github_button, _("GitHub project"));
    gtk_button_set_label(tab->app->export_settings_button, _("Export settings…"));
    gtk_button_set_label(tab->app->import_settings_button, _("Import settings…"));
    gtk_label_set_text(tab->app->about_description_label,
                       _("A lightweight, reliable GUI for tio"));
    if (tab->app->latest_version != NULL) {
        g_autofree gchar *update =
            g_strdup_printf(_("Version %s is available"), tab->app->latest_version);
        gtk_label_set_text(tab->app->update_available_label, update);
    }
    gtk_button_set_label(tab->app->download_update_button, _("Download update"));
    g_autofree gchar *version = g_strdup_printf(_("Version %s"), TIO_GUI_VERSION);
    gtk_label_set_text(tab->app->version_label, version);
    gtk_label_set_text(tab->baud_label, _("Baud"));
    replace_dropdown_row(tab->baud_dropdown, TIO_GUI_CUSTOM_BAUD_INDEX, _("Custom…"));
    replace_dropdown_row(tab->app->language_dropdown, 0, _("System default"));
    gtk_entry_set_placeholder_text(tab->custom_baud_entry, _("Custom baud"));
    gtk_widget_set_tooltip_text(tab->refresh_button, _("Refresh serial devices"));
    gtk_button_set_label(tab->connect_button,
                         tab->child_pid > 0 ? _("Disconnect") : _("Connect"));
    gtk_check_button_set_label(tab->timestamp_check, _("Timestamps"));
    gtk_check_button_set_label(tab->log_check, _("Log session"));
    gtk_check_button_set_label(tab->highlight_toggle, _("Highlight view"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->highlight_toggle),
                                _("Show a semantic view of the raw serial log"));
    gtk_entry_set_placeholder_text(tab->log_directory_entry, _("Log directory"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->choose_log_directory_button),
                                _("Choose log directory"));
    gtk_label_set_text(tab->data_bits_label, _("Data bits"));
    gtk_label_set_text(tab->stop_bits_label, _("Stop bits"));
    gtk_label_set_text(tab->parity_label, _("Parity"));
    gtk_label_set_text(tab->flow_label, _("Flow control"));
    gtk_check_button_set_label(tab->local_echo_check, _("Local echo"));
    gtk_check_button_set_label(tab->app->crt_mouse_check, _("CRT mouse: select to copy, right-click to paste"));
    gtk_check_button_set_label(tab->app->show_all_ttys_check, _("Show all TTY devices"));
    gtk_label_set_text(tab->app->language_label, _("Language"));

    gtk_label_set_text(tab->output_delay_label, _("Character delay (ms)"));
    gtk_label_set_text(tab->output_line_delay_label, _("Line delay (ms)"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->output_delay_spin),
                                _("tio --output-delay: pause between sent characters"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->output_line_delay_spin),
                                _("tio --output-line-delay: pause between sent lines"));
    gtk_label_set_text(tab->app->log_warning_label, _("Warn above (MB)"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->app->log_warning_spin),
                                _("Warn once the current log file passes this size; 0 disables it"));
    gtk_entry_set_placeholder_text(tab->log_file_entry,
                                   _("Example: {device}-{date}-{time}.log"));
    gtk_check_button_set_label(tab->log_append_check, _("Append"));
    gtk_check_button_set_label(tab->log_strip_check, _("Strip control characters"));
    gtk_button_set_label(tab->open_log_directory_button, _("Open folder"));

    gtk_button_set_label(tab->clear_terminal_button, _("Clear"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->clear_terminal_button),
                                _("Clear the terminal and its scrollback history"));
    gtk_entry_set_placeholder_text(tab->send_entry, _("Send text…"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->send_entry),
                                _("Press Up and Down to browse the send history"));
    gtk_button_set_label(tab->send_button, _("Send"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->history_button), _("Send history"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->line_ending_dropdown), _("Line ending"));
    gtk_button_set_label(tab->history_clear_button, _("Clear history"));
    gtk_label_set_text(tab->history_empty_label, _("No history yet"));
    gtk_button_set_label(tab->customize_quick_buttons, _("Customize…"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->hex_toggle),
                                _("Display incoming bytes as 16-byte hex rows"));

    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->profile_button), _("Connection profiles"));
    gtk_menu_button_set_label(tab->profile_button, _("Profiles"));
    gtk_button_set_label(tab->profile_save_button, _("Save as new profile…"));
    gtk_button_set_label(tab->profile_update_button, _("Update this profile"));
    gtk_button_set_label(tab->profile_duplicate_button, _("Duplicate…"));
    gtk_button_set_label(tab->profile_delete_button, _("Delete profile"));
    gtk_label_set_text(tab->profile_empty_label, _("No saved profiles"));

    gtk_search_entry_set_placeholder_text(tab->search_entry, _("Search terminal…"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->search_previous_button), _("Find previous"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->search_next_button), _("Find next"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->search_case_toggle), _("Match case"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(tab->search_regex_toggle), _("Regular expression"));
    gtk_button_set_label(tab->scroll_bottom_button,
                         tab->pending_output ? _("New output ↓") : _("Back to bottom ↓"));

    set_status(tab, tab->child_pid > 0 ? _("Connected") : _("Ready"));
    refresh_profile_ui(tab);
    refresh_history_ui(tab);
    update_session_label(tab);
    update_settings_previews(tab);
    retranslate_serial_controls(tab->content);
    retranslate_serial_controls(tab->sequence_window);
    tio_composer_refresh(tab->content);
    desktop_display_tick(tab);
}

void retranslate_ui(TioTab *tab)
{
    TioApp *app = tab->app;
    gboolean retranslating = app->retranslating;
    app->retranslating = TRUE;
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *other = g_ptr_array_index(app->tabs, i);
        if (other != app->active) retranslate_tab(other);
    }
    /* Shared controls must finish in the visible session's state. No notebook
       selection or tab creation is needed to update an inactive session. */
    if (app->active) retranslate_tab(app->active);
    retranslate_serial_controls(gtk_notebook_get_action_widget(app->notebook, GTK_PACK_START));
    app->retranslating = retranslating;
}

void on_language_changed(GtkDropDown *dropdown, GParamSpec *pspec, gpointer user_data)
{
    (void)pspec;
    TioApp *app = user_data;
    TioTab *tab = app->active;
    guint selected = gtk_drop_down_get_selected(dropdown);
    if (tab->app->retranslating || selected >= G_N_ELEMENTS(language_values) - 1 ||
        g_strcmp0(tab->app->settings.language, language_values[selected]) == 0) {
        return;
    }

    g_free(tab->app->settings.language);
    tab->app->settings.language = g_strdup(language_values[selected]);
    g_autoptr(GError) error = NULL;
    if (!tio_settings_save(&tab->app->settings, &error)) {
        g_warning("Could not save language setting: %s", error->message);
        return;
    }

    if (!apply_language(language_values[selected])) {
        g_warning("Locale is unavailable for language: %s", language_values[selected]);
        return;
    }
    retranslate_ui(tab);
}

void apply_theme(const char *theme)
{
    GtkSettings *settings = gtk_settings_get_default();
    if (settings == NULL) {
        return;
    }
    tio_retro_sync_palette(theme);
    if (g_strcmp0(theme, "system") == 0) {
        gtk_settings_reset_property(settings, "gtk-application-prefer-dark-theme");
    } else {
        g_object_set(settings,
                     "gtk-application-prefer-dark-theme",
                     g_strcmp0(theme, "dark") == 0,
                     NULL);
    }
    tio_retro_sync_palette(theme);
}

void on_theme_changed(GtkDropDown *dropdown, GParamSpec *pspec, gpointer user_data)
{
    (void)pspec;
    TioApp *app = user_data;
    TioTab *tab = app->active;
    guint selected = gtk_drop_down_get_selected(dropdown);
    if (tab->app->retranslating || selected >= G_N_ELEMENTS(theme_values) - 1) {
        return;
    }
    g_free(tab->app->settings.theme);
    tab->app->settings.theme = g_strdup(theme_values[selected]);
    apply_theme(tab->app->settings.theme);

    g_autoptr(GError) error = NULL;
    if (!tio_settings_save(&tab->app->settings, &error)) {
        g_warning("Could not save theme setting: %s", error->message);
    }
}

void install_css(void) { tio_workspace_install_css(); }
