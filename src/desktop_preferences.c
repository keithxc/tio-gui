/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"
#include "crt_mouse.h"

static void crt_mouse_changed(GtkCheckButton *control, gpointer data)
{
    TioApp *app = data;
    app->settings.crt_mouse = gtk_check_button_get_active(control);
}

#include "dialog_layout.h"
#include "log_rotation_controls.h"

void tio_desktop_workspace_buttons(GtkWidget *box, TioApp *app);

static gchar *timestamp_preview(TioTab *tab)
{
    guint selected = gtk_drop_down_get_selected(tab->timestamp_format_dropdown);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    if (selected == 0) {
        g_autofree gchar *base = g_date_time_format(now, "%H:%M:%S");
        return g_strdup_printf("[%s.%03d]", base, g_date_time_get_microsecond(now) / 1000);
    }
    if (selected == 1) {
        gint64 elapsed = g_get_monotonic_time() - tab->app->preview_started_at;
        return g_strdup_printf("[%02lld:%02lld:%02lld.%03lld]",
                               (long long)(elapsed / G_USEC_PER_SEC / 3600),
                               (long long)(elapsed / G_USEC_PER_SEC / 60 % 60),
                               (long long)(elapsed / G_USEC_PER_SEC % 60),
                               (long long)(elapsed / 1000 % 1000));
    }
    if (selected == 2) {
        return g_strdup("[00:00:00.250]");
    }
    if (selected == 3) {
        g_autofree gchar *base = g_date_time_format(now, "%Y-%m-%dT%H:%M:%S");
        return g_strdup_printf("[%s.%03d]", base, g_date_time_get_microsecond(now) / 1000);
    }
    return g_strdup_printf("[%lld.%03d]",
                           (long long)g_date_time_to_unix(now),
                           g_date_time_get_microsecond(now) / 1000);
}

/* The previews belong to the session on screen, so the window-level timer
   forwards to whichever that currently is. */
gboolean tick_settings_previews(gpointer user_data)
{
    TioApp *app = user_data;
    if (app->active == NULL || !gtk_widget_get_visible(app->active->workspace.advanced)) {
        return G_SOURCE_CONTINUE;
    }
    return update_settings_previews(app->active);
}

gboolean update_settings_previews(gpointer user_data)
{
    TioTab *tab = user_data;
    g_autofree gchar *timestamp = timestamp_preview(tab);
    g_autofree gchar *timestamp_text = g_strdup_printf(_("Preview: %s"), timestamp);
    tio_ui_set_label_if_changed(tab->timestamp_preview_label, timestamp_text);

    TioSessionConfig preview;
    tio_session_config_init(&preview);
    g_free(preview.device);
    preview.device = g_strdup(selected_string(tab->device_dropdown));
    g_free(preview.log_directory);
    preview.log_directory = g_strdup("/");
    g_free(preview.log_file);
    preview.log_file = g_strdup(gtk_editable_get_text(GTK_EDITABLE(tab->log_file_entry)));
    g_autofree gchar *path = build_log_path(&preview);
    g_autofree gchar *basename = g_path_get_basename(path);
    g_autofree gchar *filename_text = g_strdup_printf(_("Preview: %s"), basename);
    tio_ui_set_label_if_changed(tab->log_filename_preview_label, filename_text);
    tio_session_config_clear(&preview);
    return G_SOURCE_CONTINUE;
}

static void on_log_filename_format_changed(GtkDropDown *dropdown,
                                           GParamSpec *pspec,
                                           gpointer user_data)
{
    (void)pspec;
    TioTab *tab = user_data;
    guint selected = gtk_drop_down_get_selected(dropdown);
    gboolean custom = selected == TIO_GUI_CUSTOM_LOG_FILENAME_INDEX;
    gtk_widget_set_visible(GTK_WIDGET(tab->log_file_entry), custom);
    if (!custom && selected < G_N_ELEMENTS(log_filename_templates) - 1) {
        gtk_editable_set_text(GTK_EDITABLE(tab->log_file_entry),
                              log_filename_templates[selected]);
    }
    update_settings_previews(tab);
}

static void on_timestamp_format_changed(GtkDropDown *dropdown,
                                        GParamSpec *pspec,
                                        gpointer user_data)
{
    (void)dropdown;
    (void)pspec;
    update_settings_previews(user_data);
}

/* The controls for one connection. Built per session and parented into that
   session's expander, so each tab configures its own link. */
void build_session_settings(TioTab *tab)
{
    tab->session_section_label = GTK_LABEL(make_label(_("Session")));
    gtk_widget_add_css_class(GTK_WIDGET(tab->session_section_label), "settings-section-title");

    GtkWidget *session_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    gtk_widget_add_css_class(session_card, "settings-card");

    GtkWidget *timestamp_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    tab->timestamp_format_label = GTK_LABEL(make_label(_("Timestamp format")));
    gtk_widget_set_hexpand(GTK_WIDGET(tab->timestamp_format_label), TRUE);
    const char *timestamp_names[] = {
        _("24-hour"), _("Since start"), _("Since previous"), _("ISO 8601"),
        _("Unix epoch"), NULL,
    };
    tab->timestamp_format_dropdown = make_string_dropdown(
        timestamp_names,
        value_index(timestamp_format_values, tab->config.timestamp_format, 3));
    gtk_box_append(GTK_BOX(timestamp_row), GTK_WIDGET(tab->timestamp_format_label));
    gtk_box_append(GTK_BOX(timestamp_row), GTK_WIDGET(tab->timestamp_format_dropdown));
    gtk_box_append(GTK_BOX(session_card), timestamp_row);
    tab->timestamp_format_hint =
        GTK_LABEL(make_label(_("Applied when line timestamps are enabled")));
    gtk_label_set_wrap(tab->timestamp_format_hint, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(tab->timestamp_format_hint), "settings-hint");
    gtk_box_append(GTK_BOX(session_card), GTK_WIDGET(tab->timestamp_format_hint));

    tab->timestamp_preview_label = GTK_LABEL(make_label(""));
    tio_dialog_wrap(tab->timestamp_preview_label);
    gtk_widget_add_css_class(GTK_WIDGET(tab->timestamp_preview_label), "settings-hint");
    gtk_box_append(GTK_BOX(session_card), GTK_WIDGET(tab->timestamp_preview_label));

    gtk_box_append(GTK_BOX(session_card), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    GtkWidget *filename_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    tab->log_filename_format_label = GTK_LABEL(make_label(_("Log filename")));
    gtk_widget_set_hexpand(GTK_WIDGET(tab->log_filename_format_label), TRUE);
    const char *filename_names[] = {
        _("tio-gui default"), _("Date first"), _("Device first"), _("Custom…"), NULL,
    };
    guint filename_index = tab->config.log_file[0] == '\0'
                               ? 0
                               : value_index(log_filename_templates,
                                             tab->config.log_file,
                                             TIO_GUI_CUSTOM_LOG_FILENAME_INDEX);
    tab->log_filename_dropdown = make_string_dropdown(filename_names, filename_index);
    gtk_box_append(GTK_BOX(filename_row), GTK_WIDGET(tab->log_filename_format_label));
    gtk_box_append(GTK_BOX(filename_row), GTK_WIDGET(tab->log_filename_dropdown));
    gtk_box_append(GTK_BOX(session_card), filename_row);
    tab->log_file_entry = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(tab->log_file_entry,
                                   _("Example: {device}-{date}-{time}.log"));
    gtk_editable_set_text(GTK_EDITABLE(tab->log_file_entry),
                          filename_index == TIO_GUI_CUSTOM_LOG_FILENAME_INDEX
                              ? tab->config.log_file
                              : log_filename_templates[filename_index]);
    gtk_widget_set_visible(GTK_WIDGET(tab->log_file_entry),
                           filename_index == TIO_GUI_CUSTOM_LOG_FILENAME_INDEX);
    gtk_box_append(GTK_BOX(session_card), GTK_WIDGET(tab->log_file_entry));
    tab->log_filename_preview_label = GTK_LABEL(make_label(""));
    tio_dialog_wrap(tab->log_filename_preview_label);
    gtk_widget_add_css_class(GTK_WIDGET(tab->log_filename_preview_label), "settings-hint");
    gtk_box_append(GTK_BOX(session_card), GTK_WIDGET(tab->log_filename_preview_label));
    tab->session_settings_card = session_card;

    tab->connection_section_label = GTK_LABEL(make_label(_("Connection and logging")));
    tab->connection_settings_box = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 6));
    gtk_widget_add_css_class(GTK_WIDGET(tab->connection_settings_box), "settings-card");
    GtkWidget *rotation = tio_log_rotation_controls(&tab->config);
    gtk_box_append(tab->connection_settings_box, rotation);
    g_object_set_data(G_OBJECT(tab->content), "log-rotation-controls", rotation);

    g_signal_connect(tab->timestamp_format_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_timestamp_format_changed),
                     tab);
    g_signal_connect(tab->log_filename_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_log_filename_format_changed),
                     tab);
    g_signal_connect_swapped(tab->log_file_entry,
                             "changed",
                             G_CALLBACK(update_settings_previews),
                             tab);
}

/* A read-only view follows stable session IDs, never notebook positions. */
GtkWidget *build_settings_popover(TioApp *app)
{
    const char *language_names[] = {_("System default"), "简体中文", "繁體中文", "English", "日本語", "Deutsch", "한국어", NULL};
    TioAppearanceUi appearance = tio_appearance_ui_new(language_names,
        value_index(language_values, app->settings.language, 0), value_index(theme_values, app->settings.theme, 0));
    GtkWidget *root = appearance.root;
    app->settings_title_label = appearance.title; app->appearance_section_label = appearance.appearance;
    app->theme_label = appearance.theme_label; app->language_label = appearance.language_label;
    app->theme_dropdown = appearance.theme; app->language_dropdown = appearance.language;
    tio_adaptive_dropdown_configure(app->theme_dropdown, FALSE);
    tio_adaptive_dropdown_configure(app->language_dropdown, FALSE);

    /* What is left in the popover applies to the whole window. */
    app->general_section_label = GTK_LABEL(make_label(_("General")));
    gtk_widget_add_css_class(GTK_WIDGET(app->general_section_label),
                             "settings-section-title");
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(app->general_section_label));
    app->general_settings_box = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 6));
    gtk_widget_add_css_class(GTK_WIDGET(app->general_settings_box), "settings-card");
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(app->general_settings_box));

    app->show_all_ttys_check =
        GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Show all TTY devices")));
    tio_ui_wrap_check(app->show_all_ttys_check, 28);
    gtk_check_button_set_active(app->show_all_ttys_check, app->settings.show_all_ttys);
    GtkWidget *general_row = make_settings_row(GTK_WIDGET(app->general_settings_box));
    gtk_box_append(GTK_BOX(general_row), GTK_WIDGET(app->show_all_ttys_check));

    app->restore_tabs_check =
        GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Reopen sessions on startup")));
    tio_ui_wrap_check(app->restore_tabs_check, 28);
    gtk_widget_set_tooltip_text(GTK_WIDGET(app->restore_tabs_check),
                                _("Reopen the tabs that were open last time, without connecting"));
    gtk_check_button_set_active(app->restore_tabs_check, app->settings.restore_tabs);
    GtkWidget *restore_row = make_settings_row(GTK_WIDGET(app->general_settings_box));
    gtk_box_append(GTK_BOX(restore_row), GTK_WIDGET(app->restore_tabs_check));
    app->crt_mouse_check = GTK_CHECK_BUTTON(tio_crt_mouse_preference(app->settings.crt_mouse,
        ui_translate, G_CALLBACK(crt_mouse_changed), app));
    gtk_box_append(app->general_settings_box, GTK_WIDGET(app->crt_mouse_check));

    app->log_warning_label = GTK_LABEL(make_label(_("Warn above (MB)")));
    app->log_warning_spin =
        make_spin_button(app->settings.log_warning_mb, 65536.0, 16.0);
    GtkWidget *warning_row = make_settings_row(GTK_WIDGET(app->general_settings_box));
    append_labelled(warning_row,
                    app->log_warning_label,
                    GTK_WIDGET(app->log_warning_spin));

    app->backup_section_label = GTK_LABEL(make_label(_("Backup")));
    gtk_widget_add_css_class(GTK_WIDGET(app->backup_section_label), "settings-section-title");
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(app->backup_section_label));

    app->export_settings_button = GTK_BUTTON(gtk_button_new_with_label(_("Export settings…")));
    app->import_settings_button = GTK_BUTTON(gtk_button_new_with_label(_("Import settings…")));
    GtkWidget *backup_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(backup_card, "settings-card");
    gtk_widget_set_hexpand(GTK_WIDGET(app->export_settings_button), TRUE);
    gtk_widget_set_hexpand(GTK_WIDGET(app->import_settings_button), TRUE);
    /* Match the native Backup card: related actions share a row when they
     * fit, and become complete stacked targets at narrower popup widths. */
    GtkWidget *backup_row = tio_ui_wrap_row(8);
    gtk_box_append(GTK_BOX(backup_card), backup_row);
    gtk_box_append(GTK_BOX(backup_row), GTK_WIDGET(app->export_settings_button));
    gtk_box_append(GTK_BOX(backup_row), GTK_WIDGET(app->import_settings_button));
    GtkWidget *portable_button = gtk_button_new_with_label(_("Export portable settings…"));
    gtk_widget_set_tooltip_text(portable_button, _("Profiles, buttons and sequences; excludes local paths, device identities and send history"));
    g_object_set_data(G_OBJECT(portable_button), "portable", GINT_TO_POINTER(TRUE));
    g_signal_connect(portable_button, "clicked", G_CALLBACK(on_export_settings_clicked), app);
    GtkWidget *backup_buttons[] = {GTK_WIDGET(app->export_settings_button),
                                  GTK_WIDGET(app->import_settings_button), portable_button};
    for (guint i = 0; i < G_N_ELEMENTS(backup_buttons); ++i)
        tio_adaptive_label_configure(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(backup_buttons[i]))));
    gtk_box_append(GTK_BOX(backup_card), portable_button);
    tio_desktop_workspace_buttons(backup_card, app);
    gtk_box_append(GTK_BOX(root), backup_card);

    app->about_section_label = GTK_LABEL(make_label(_("About")));
    gtk_widget_add_css_class(GTK_WIDGET(app->about_section_label), "settings-section-title");
    gtk_widget_set_hexpand(GTK_WIDGET(app->about_section_label), TRUE);
    gtk_widget_set_valign(GTK_WIDGET(app->about_section_label), GTK_ALIGN_CENTER);
    tio_adaptive_label_configure(app->about_section_label);
    /* Keep the project action beside the section title, above the card, so
     * it is fully visible with the heading. Wrap naturally when space runs out. */
    GtkWidget *about_header = tio_ui_wrap_row(8);
    app->github_button = GTK_BUTTON(gtk_button_new_with_label(_("GitHub project")));
    gtk_widget_add_css_class(GTK_WIDGET(app->github_button), "flat");
    tio_adaptive_label_configure(GTK_LABEL(gtk_button_get_child(app->github_button)));
    gtk_box_append(GTK_BOX(about_header), GTK_WIDGET(app->about_section_label));
    gtk_box_append(GTK_BOX(about_header), GTK_WIDGET(app->github_button));
    gtk_box_append(GTK_BOX(root), about_header);

    GtkWidget *about_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(about_card, "settings-card");

    g_autofree gchar *version = g_strdup_printf(_("Version %s"), TIO_GUI_VERSION);
    app->version_label = GTK_LABEL(gtk_label_new(version));
    gtk_widget_add_css_class(GTK_WIDGET(app->version_label), "settings-version");
    gtk_label_set_xalign(app->version_label, 0.0F);
    tio_adaptive_label_configure(app->version_label);
    gtk_widget_set_hexpand(GTK_WIDGET(app->version_label), TRUE);
    GtkWidget *about_button = gtk_button_new_with_label(_("About / diagnostics…"));
    g_signal_connect(about_button, "clicked", G_CALLBACK(on_about_clicked), app);
    gtk_widget_set_halign(about_button, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(about_card), GTK_WIDGET(app->version_label));
    gtk_box_append(GTK_BOX(about_card), about_button);
    app->about_description_label =
        GTK_LABEL(make_label(_("A lightweight, reliable GUI for tio")));
    tio_dialog_wrap(app->about_description_label);
    gtk_widget_add_css_class(GTK_WIDGET(app->about_description_label), "settings-hint");
    gtk_box_append(GTK_BOX(about_card), GTK_WIDGET(app->about_description_label));
    gtk_box_append(GTK_BOX(root), about_card);

    g_signal_connect(app->theme_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_theme_changed),
                     app);
    g_signal_connect(app->language_dropdown,
                     "notify::selected",
                     G_CALLBACK(on_language_changed),
                     app);
    g_signal_connect(app->github_button, "clicked", G_CALLBACK(on_github_clicked), app);
    g_signal_connect(app->export_settings_button,
                     "clicked",
                     G_CALLBACK(on_export_settings_clicked),
                     app);
    g_signal_connect(app->import_settings_button,
                     "clicked",
                     G_CALLBACK(on_import_settings_clicked),
                     app);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 540);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), tio_ui_clamp_width(root, 540));
    return scroll;
}
