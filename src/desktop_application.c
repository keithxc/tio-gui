/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"
#include "release_ui.h"

void activate(GtkApplication *application, gpointer user_data)
{
    (void)user_data;

    /* A second launch must reuse the running session instead of opening a
       window that cannot own the same serial device. */
    GtkWidget *existing = g_object_get_data(G_OBJECT(application), "tio-gui-window");
    if (existing != NULL) {
        gtk_window_present(GTK_WINDOW(existing));
        TioApp *running = g_object_get_data(G_OBJECT(existing), "tio-gui");
        if (running != NULL) {
            (void)tio_app_add_tab(running);
        }
        return;
    }

    TioApp *app = g_new0(TioApp, 1);
    app->tabs = g_ptr_array_new();
    tio_settings_init(&app->settings);
    tio_settings_load(&app->settings);

    const char *development_language = g_getenv("TIO_GUI_LANGUAGE");
    if (development_language != NULL && development_language[0] != '\0') {
        g_free(app->settings.language);
        app->settings.language = g_strdup(development_language);
    }
    apply_theme(app->settings.theme);

    install_css();

    app->window = gtk_application_window_new(application);
    g_object_set_data_full(G_OBJECT(app->window), "tio-gui", app, tio_app_free);
    g_object_set_data(G_OBJECT(application), "tio-gui-window", app->window);
    gtk_window_set_title(GTK_WINDOW(app->window),
                         g_getenv("TIO_GUI_NON_UNIQUE") != NULL
                             ? "tio-gui — Preview"
                             : "tio-gui");
    gtk_window_set_default_size(GTK_WINDOW(app->window), 1000, 720);

    /* The window owns the menu and the notebook; every session lives on a page
       inside it. */
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(GTK_WINDOW(app->window), root);
    app->notebook = GTK_NOTEBOOK(gtk_notebook_new());
    gtk_notebook_set_scrollable(app->notebook, TRUE);
    g_signal_connect(app->notebook, "page-reordered", G_CALLBACK(on_notebook_reordered), app);
    gtk_notebook_set_show_border(app->notebook, FALSE);
    gtk_widget_set_vexpand(GTK_WIDGET(app->notebook), TRUE);

    app->settings_button = GTK_MENU_BUTTON(gtk_menu_button_new());
    gtk_menu_button_set_icon_name(app->settings_button, "emblem-system-symbolic");
    gtk_widget_set_tooltip_text(GTK_WIDGET(app->settings_button), _("Application settings"));
    tio_ui_message(GTK_WIDGET(app->settings_button), "i18n-tooltip", "Application settings");
    app->settings_popover = GTK_POPOVER(gtk_popover_new());
    gtk_popover_set_position(app->settings_popover, GTK_POS_BOTTOM);
    gtk_widget_set_halign(GTK_WIDGET(app->settings_popover), GTK_ALIGN_START);
    gtk_popover_set_offset(app->settings_popover, 12, 0);
    gtk_popover_set_child(app->settings_popover, build_settings_popover(app));
    gtk_menu_button_set_popover(app->settings_button, GTK_WIDGET(app->settings_popover));

    app->new_tab_button = GTK_BUTTON(gtk_button_new_from_icon_name("list-add-symbolic"));
    gtk_button_set_has_frame(app->new_tab_button, FALSE);
    gtk_widget_set_tooltip_text(GTK_WIDGET(app->new_tab_button), _("New session"));
    tio_ui_message(GTK_WIDGET(app->new_tab_button), "i18n-tooltip", "New session");
    g_signal_connect_swapped(app->new_tab_button, "clicked", G_CALLBACK(tio_app_add_tab), app);

    GtkWidget *chrome = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *actions = tio_adaptive_bar_new(2);
    gtk_widget_add_css_class(actions, "tio-header-actions");
    tio_release_ui_attach(GTK_WINDOW(app->window), GTK_WIDGET(app->notebook), actions,
                          ui_language_current(), ui_translate);
    GtkWidget *tools = gtk_menu_button_new();
    gtk_menu_button_set_label(GTK_MENU_BUTTON(tools), _("Tools"));
    GtkWidget *tools_popover = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(tools_popover), build_tools_popover(app));
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(tools), tools_popover);
    tio_ui_message(tools, "i18n-label", "Tools");
    GtkWidget *search = gtk_button_new_from_icon_name("edit-find-symbolic");
    gtk_widget_set_tooltip_text(search, _("Search terminal…"));
    tio_ui_message(search, "i18n-tooltip", "Search terminal…");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(search), "win.search");
    tio_adaptive_bar_append(actions, tools, 60);
    tio_adaptive_bar_append(actions, search, 80);
    tio_adaptive_bar_append(actions, GTK_WIDGET(app->settings_button), 30);
    tio_adaptive_bar_append(actions, GTK_WIDGET(app->new_tab_button), 90);
    gtk_box_append(GTK_BOX(chrome), actions);
    tio_ui_attach_unified_chrome(GTK_WINDOW(app->window), root, GTK_WIDGET(app->notebook), chrome);
    gtk_notebook_set_action_widget(app->notebook, chrome, GTK_PACK_START);
    apply_theme(app->settings.theme);

    g_signal_connect(app->notebook, "switch-page", G_CALLBACK(on_notebook_switch_page), app);

    install_shortcuts(application, app);

    /* Reopen the recorded sessions, configured but not connected: reconnecting
       serial ports unasked is not a safe default. */
    if (app->settings.restore_tabs && app->settings.tab_configs->len > 0) {
        for (guint index = 0; index < app->settings.tab_configs->len; ++index) {
            const TioSessionConfig *session =
                g_ptr_array_index(app->settings.tab_configs, index);
            TioTab *restored = tio_app_add_tab(app);
            tio_session_config_copy(&restored->config, session);
            apply_session_config(restored, &restored->config);
            update_quick_buttons(restored);
            update_tab_label(restored);
        }
        gtk_notebook_set_current_page(app->notebook, 0);
    } else {
        (void)tio_app_add_tab(app);
    }

    g_signal_connect(app->window,
                     "close-request",
                     G_CALLBACK(on_window_close_request),
                     app);
    g_signal_connect(app->window, "destroy", G_CALLBACK(on_window_destroy), application);

    app->preview_started_at = g_get_monotonic_time();
    tick_settings_previews(app);
    app->settings_preview_timer = g_timeout_add(250, tick_settings_previews, app);
    gtk_window_present(GTK_WINDOW(app->window));
}

int on_command_line(GApplication *application, GApplicationCommandLine *command, gpointer data)
{
    (void)data;
    GVariantDict *options = g_application_command_line_get_options_dict(command);
    const char *device = NULL, *baud = NULL;
    g_auto(GStrv) remaining = NULL;
    g_variant_dict_lookup(options, "device", "&s", &device);
    g_variant_dict_lookup(options, "baud", "&s", &baud);
    g_variant_dict_lookup(options, G_OPTION_REMAINING, "^as", &remaining);
    if (remaining && remaining[0]) {
        if (device || remaining[1]) {
            g_application_command_line_printerr(command, "Specify exactly one serial device.\n"); return 2;
        }
        device = remaining[0];
    }
    if ((baud && !baud_is_valid(baud)) ||
        (device && (!*device || *device == '-' || strpbrk(device, "\r\n"))) ||
        (g_variant_dict_contains(options, "connect") && g_variant_dict_contains(options, "no-connect"))) {
        g_application_command_line_printerr(command, "Invalid device, baud rate, or conflicting connection options.\n"); return 2;
    }
    g_application_activate(application);
    GtkWidget *window = g_object_get_data(G_OBJECT(application), "tio-gui-window");
    TioApp *app = window ? g_object_get_data(G_OBJECT(window), "tio-gui") : NULL;
    if (!app || !app->active) return 1;
    TioTab *tab = app->active;
    if (device) {
        g_free(tab->config.device); tab->config.device = g_strdup(device);
        g_clear_pointer(&tab->config.device_id, g_free);
        tab->config.auto_connect = 0;
        GtkStringList *model = GTK_STRING_LIST(gtk_drop_down_get_model(tab->device_dropdown));
        gtk_string_list_append(model, device);
        gtk_drop_down_set_selected(tab->device_dropdown, g_list_model_get_n_items(G_LIST_MODEL(model)) - 1);
    }
    if (baud) { g_free(tab->config.baud); tab->config.baud = g_strdup(baud); }
    apply_session_config(tab, &tab->config);
    update_tab_label(tab);
    if ((device || g_variant_dict_contains(options, "connect")) && !g_variant_dict_contains(options, "no-connect")) connect_tio(tab);
    return 0;
}
