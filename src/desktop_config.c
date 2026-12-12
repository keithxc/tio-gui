/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"
#include "log_rotation_controls.h"
#include "serial_composer.h"
#include "command_deck.h"
#include "crt_display.h"

void capture_session_config(TioTab *tab, TioSessionConfig *config)
{
    /* Preserve non-widget settings such as quick buttons in profile/tab snapshots. */
    if (config != &tab->config) tio_session_config_copy(config, &tab->config);
    const char *device = selected_string(tab->device_dropdown);
    if (device != NULL) {
        g_free(config->device);
        config->device = g_strdup(device);
        g_free(config->device_id);
        config->device_id = device_stable_id(device);
    }

    const char *baud = selected_baud(tab);
    if (baud_is_valid(baud)) {
        g_free(config->baud);
        config->baud = g_strdup(baud);
    }

    g_free(config->data_bits);
    config->data_bits = g_strdup(selected_string(tab->data_bits_dropdown));
    g_free(config->stop_bits);
    config->stop_bits = g_strdup(selected_string(tab->stop_bits_dropdown));
    g_free(config->parity);
    config->parity = g_strdup(selected_string(tab->parity_dropdown));
    g_free(config->flow);
    config->flow = g_strdup(selected_string(tab->flow_dropdown));
    g_free(config->line_ending);
    config->line_ending =
        g_strdup(line_ending_values[gtk_drop_down_get_selected(tab->line_ending_dropdown)]);
    g_free(config->log_directory);
    config->log_directory =
        g_strdup(gtk_editable_get_text(GTK_EDITABLE(tab->log_directory_entry)));
    g_free(config->log_file);
    config->log_file = g_strdup(gtk_editable_get_text(GTK_EDITABLE(tab->log_file_entry)));

    config->capture_part_mb = (guint)gtk_spin_button_get_value_as_int(tab->capture_part_spin);
    config->capture_part_seconds = (guint)gtk_spin_button_get_value_as_int(tab->capture_time_spin);
    config->capture_keep_files = (guint)gtk_spin_button_get_value_as_int(tab->capture_keep_spin);
    config->capture_disk_mb = (guint)gtk_spin_button_get_value_as_int(tab->capture_disk_spin);
    config->reconnect = gtk_check_button_get_active(tab->reconnect_check);
    config->connection_notify = gtk_check_button_get_active(tab->connection_notify_check);
    config->connection_sound = gtk_check_button_get_active(tab->connection_sound_check);
    config->auto_connect = gtk_drop_down_get_selected(tab->auto_connect_dropdown);
    g_free(config->exclude_devices);
    config->exclude_devices = g_strdup(gtk_editable_get_text(GTK_EDITABLE(tab->exclude_devices_entry)));
    g_free(config->exclude_drivers);
    config->exclude_drivers = g_strdup(gtk_editable_get_text(GTK_EDITABLE(tab->exclude_drivers_entry)));
    g_free(config->exclude_tids);
    config->exclude_tids = g_strdup(gtk_editable_get_text(GTK_EDITABLE(tab->exclude_tids_entry)));
    config->dtr_default = gtk_drop_down_get_selected(tab->dtr_default);
    config->rts_default = gtk_drop_down_get_selected(tab->rts_default);
    config->line_pulse_ms = (guint)gtk_spin_button_get_value_as_int(tab->line_pulse_spin);
    config->rs485 = gtk_check_button_get_active(tab->rs485_check);
    g_free(config->rs485_config);
    config->rs485_config = g_strdup(gtk_editable_get_text(GTK_EDITABLE(tab->rs485_entry)));
    config->local_echo = gtk_check_button_get_active(tab->local_echo_check);
    config->hex_output = gtk_toggle_button_get_active(tab->hex_toggle);
    config->timestamps = gtk_check_button_get_active(tab->timestamp_check);
    g_free(config->timestamp_format);
    config->timestamp_format = g_strdup(
        timestamp_format_values[gtk_drop_down_get_selected(tab->timestamp_format_dropdown)]);
    config->logging = gtk_check_button_get_active(tab->log_check);
    config->log_append = gtk_check_button_get_active(tab->log_append_check);
    config->log_strip = gtk_check_button_get_active(tab->log_strip_check);
    config->output_delay = (guint)gtk_spin_button_get_value_as_int(tab->output_delay_spin);
    config->output_line_delay =
        (guint)gtk_spin_button_get_value_as_int(tab->output_line_delay_spin);
}

void apply_session_config(TioTab *tab, const TioSessionConfig *config)
{
    if (config != &tab->config) {
        g_autofree gchar *name = g_strdup(tab->config.tab_name);
        tio_session_config_copy(&tab->config, config);
        g_free(tab->config.tab_name);
        tab->config.tab_name = g_steal_pointer(&name);
        config = &tab->config;
    }
    if (tab->content) {
        tio_command_deck_page_refresh(tab->content);
        tio_composer_refresh(tab->content);
        tio_log_rotation_controls_sync(g_object_get_data(G_OBJECT(tab->content), "log-rotation-controls"));
    }
    g_autofree gchar *resolved = device_from_stable_id(config->device_id);
    const char *device = resolved != NULL ? resolved : config->device;
    if (device != NULL) {
        GtkStringList *model = GTK_STRING_LIST(gtk_drop_down_get_model(tab->device_dropdown));
        gboolean found = FALSE;
        for (guint i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(model)); ++i)
            if (g_strcmp0(gtk_string_list_get_string(model, i), device) == 0) { found = TRUE; break; }
        if (!found) gtk_string_list_append(model, device);
        select_string(tab->device_dropdown, device);
    }

    select_baud(tab, config->baud);
    select_string(tab->data_bits_dropdown, config->data_bits);
    select_string(tab->stop_bits_dropdown, config->stop_bits);
    select_string(tab->parity_dropdown, config->parity);
    select_string(tab->flow_dropdown, config->flow);
    gtk_drop_down_set_selected(tab->line_ending_dropdown,
                               value_index(line_ending_values, config->line_ending, 2));
    gtk_check_button_set_active(tab->local_echo_check, config->local_echo);
    gtk_toggle_button_set_active(tab->hex_toggle, config->hex_output);
    TioCrtDisplay *display = tio_crt_display_get(tab->content);
    if (display && (config->hex_output != (tio_crt_display_mode(display) != TIO_DISPLAY_TEXT)))
        tio_crt_display_set_mode(display, config->hex_output ? TIO_DISPLAY_HEX : TIO_DISPLAY_TEXT);
    gtk_drop_down_set_selected(
        tab->timestamp_format_dropdown,
        value_index(timestamp_format_values, config->timestamp_format, 3));
    gtk_check_button_set_active(tab->log_check, config->logging);
    /* Enabling logging suggests timestamps through on_log_toggled. Restore the
       saved timestamp choice afterward instead of keeping that suggestion. */
    gtk_check_button_set_active(tab->timestamp_check, config->timestamps);
    gtk_check_button_set_active(tab->log_append_check, config->log_append);
    gtk_check_button_set_active(tab->log_strip_check, config->log_strip);
    gtk_editable_set_text(GTK_EDITABLE(tab->log_directory_entry), config->log_directory);
    guint filename_index = config->log_file[0] == '\0'
                               ? 0
                               : value_index(log_filename_templates,
                                             config->log_file,
                                             TIO_GUI_CUSTOM_LOG_FILENAME_INDEX);
    gtk_drop_down_set_selected(tab->log_filename_dropdown, filename_index);
    gtk_editable_set_text(GTK_EDITABLE(tab->log_file_entry),
                          filename_index == TIO_GUI_CUSTOM_LOG_FILENAME_INDEX
                              ? config->log_file
                              : log_filename_templates[filename_index]);
    gtk_widget_set_visible(GTK_WIDGET(tab->log_file_entry),
                           filename_index == TIO_GUI_CUSTOM_LOG_FILENAME_INDEX);
    gtk_spin_button_set_value(tab->capture_part_spin, config->capture_part_mb);
    gtk_spin_button_set_value(tab->capture_time_spin, config->capture_part_seconds);
    gtk_spin_button_set_value(tab->capture_keep_spin, config->capture_keep_files);
    gtk_spin_button_set_value(tab->capture_disk_spin, config->capture_disk_mb);
    gtk_check_button_set_active(tab->reconnect_check, config->reconnect);
    gtk_check_button_set_active(tab->connection_notify_check, config->connection_notify);
    gtk_check_button_set_active(tab->connection_sound_check, config->connection_sound);
    gtk_drop_down_set_selected(tab->auto_connect_dropdown, config->auto_connect);
    gtk_editable_set_text(GTK_EDITABLE(tab->exclude_devices_entry), config->exclude_devices);
    gtk_editable_set_text(GTK_EDITABLE(tab->exclude_drivers_entry), config->exclude_drivers);
    gtk_editable_set_text(GTK_EDITABLE(tab->exclude_tids_entry), config->exclude_tids);
    gtk_drop_down_set_selected(tab->dtr_default, config->dtr_default);
    gtk_drop_down_set_selected(tab->rts_default, config->rts_default);
    gtk_spin_button_set_value(tab->line_pulse_spin, config->line_pulse_ms);
    gtk_check_button_set_active(tab->rs485_check, config->rs485);
    gtk_editable_set_text(GTK_EDITABLE(tab->rs485_entry), config->rs485_config);
    gtk_spin_button_set_value(tab->output_delay_spin, config->output_delay);
    gtk_spin_button_set_value(tab->output_line_delay_spin, config->output_line_delay);
    update_quick_buttons(tab);
    update_session_label(tab);
}

/* ---------------------------------------------------------------- profiles */

void capture_all_settings(TioTab *tab)
{
    capture_session_config(tab, &tab->config);
    tio_session_config_copy(&tab->app->settings.defaults, &tab->config);
    tab->app->settings.show_all_ttys = gtk_check_button_get_active(tab->app->show_all_ttys_check);
    tab->app->settings.restore_tabs =
        gtk_check_button_get_active(tab->app->restore_tabs_check);
    tab->app->settings.advanced_expanded =
        gtk_expander_get_expanded(GTK_EXPANDER(tab->session_settings_expander));
    tab->app->settings.log_warning_mb =
        (guint)gtk_spin_button_get_value_as_int(tab->app->log_warning_spin);
}
