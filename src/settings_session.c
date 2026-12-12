/* SPDX-License-Identifier: GPL-3.0-only */

#include "settings_internal.h"
#include "quick_groups.h"

void tio_settings_replace_string(gchar **destination, const char *value)
{
    gchar *copy = g_strdup(value);
    g_free(*destination);
    *destination = copy;
}

void tio_session_config_init(TioSessionConfig *config)
{
    g_return_if_fail(config != NULL);

    const char *documents = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS);
    g_autofree gchar *fallback_documents = NULL;
    if (documents == NULL || documents[0] == '\0') {
        fallback_documents = g_build_filename(g_get_home_dir(), "Documents", NULL);
        documents = fallback_documents;
    }

    *config = (TioSessionConfig){
        .tab_name = g_strdup(""),
        .baud = g_strdup("115200"),
        .capture_part_mb = 16,
        .capture_part_seconds = 0,
        .capture_keep_files = 8,
        .capture_disk_mb = 128,
        .reconnect = TRUE,
        .exclude_devices = g_strdup(""),
        .exclude_drivers = g_strdup(""),
        .exclude_tids = g_strdup(""),
        .line_pulse_ms = 100,
        .timed_interval_ms = 1000,
        .timed_count = 0,
        .rs485_config = g_strdup(""),
        .data_bits = g_strdup("8"),
        .stop_bits = g_strdup("1"),
        .parity = g_strdup("none"),
        .flow = g_strdup("none"),
        .timestamp_format = g_strdup("iso8601"),
        .line_ending = g_strdup("cr"),
        .log_directory = g_build_filename(documents, "tio-gui", NULL),
        .log_file = g_strdup(""),
        .log_strip = TRUE,
    };

    static const char *const default_labels[TIO_GUI_QUICK_BUTTON_COUNT] = {
        "Ctrl-C", "Enter", "Tab", "Escape",
    };
    static const char *const default_payloads[TIO_GUI_QUICK_BUTTON_COUNT] = {
        "\\x03", "\\r", "\\t", "\\x1b",
    };
    for (guint index = 0; index < TIO_GUI_QUICK_BUTTON_COUNT; ++index) {
        config->quick_labels[index] = g_strdup(default_labels[index]);
        config->quick_payloads[index] = g_strdup(default_payloads[index]);
    }
}

void tio_session_config_copy(TioSessionConfig *destination, const TioSessionConfig *source)
{
    g_return_if_fail(destination != NULL);
    g_return_if_fail(source != NULL);

    if (destination == source) {
        return;
    }

    g_clear_pointer(&destination->quick_groups, g_ptr_array_unref);
    destination->quick_groups = tio_quick_groups_copy(source->quick_groups);
    tio_settings_replace_string(&destination->tab_name, source->tab_name);
    tio_settings_replace_string(&destination->device, source->device);
    tio_settings_replace_string(&destination->device_id, source->device_id);
    tio_settings_replace_string(&destination->baud, source->baud);
    tio_settings_replace_string(&destination->data_bits, source->data_bits);
    tio_settings_replace_string(&destination->stop_bits, source->stop_bits);
    tio_settings_replace_string(&destination->parity, source->parity);
    tio_settings_replace_string(&destination->flow, source->flow);
    tio_settings_replace_string(&destination->line_ending, source->line_ending);
    tio_settings_replace_string(&destination->timestamp_format, source->timestamp_format);
    tio_settings_replace_string(&destination->log_directory, source->log_directory);
    tio_settings_replace_string(&destination->log_file, source->log_file);
    tio_settings_replace_string(&destination->rs485_config, source->rs485_config);
    destination->rs485 = source->rs485;
    destination->capture_part_mb = source->capture_part_mb;
    destination->capture_part_seconds = source->capture_part_seconds;
    destination->capture_keep_files = source->capture_keep_files;
    destination->capture_disk_mb = source->capture_disk_mb;
    destination->reconnect = source->reconnect;
    destination->connection_notify = source->connection_notify;
    destination->connection_sound = source->connection_sound;
    destination->auto_connect = source->auto_connect;
    tio_settings_replace_string(&destination->exclude_devices, source->exclude_devices);
    tio_settings_replace_string(&destination->exclude_drivers, source->exclude_drivers);
    tio_settings_replace_string(&destination->exclude_tids, source->exclude_tids);

    destination->dtr_default = source->dtr_default;
    destination->rts_default = source->rts_default;
    destination->line_pulse_ms = source->line_pulse_ms;
    destination->local_echo = source->local_echo;
    destination->hex_output = source->hex_output;
    destination->timestamps = source->timestamps;
    destination->output_delay = source->output_delay;
    destination->output_line_delay = source->output_line_delay;
    destination->timed_interval_ms = source->timed_interval_ms;
    destination->timed_count = source->timed_count;
    destination->logging = source->logging;
    destination->log_append = source->log_append;
    destination->log_rotate_mb = source->log_rotate_mb;
    destination->log_rotate_seconds = source->log_rotate_seconds;
    destination->log_keep_files = source->log_keep_files;
    destination->log_strip = source->log_strip;
    for (guint index = 0; index < TIO_GUI_QUICK_BUTTON_COUNT; ++index) {
        tio_settings_replace_string(&destination->quick_labels[index], source->quick_labels[index]);
        tio_settings_replace_string(&destination->quick_payloads[index], source->quick_payloads[index]);
        destination->quick_delays[index] = source->quick_delays[index];
        destination->quick_modes[index] = source->quick_modes[index];
        destination->quick_endings[index] = source->quick_endings[index];
        destination->quick_crcs[index] = source->quick_crcs[index];

    }
}

void tio_session_config_clear(TioSessionConfig *config)
{
    if (config == NULL) {
        return;
    }

    g_clear_pointer(&config->quick_groups, g_ptr_array_unref);
    g_clear_pointer(&config->rs485_config, g_free);
    g_clear_pointer(&config->exclude_devices, g_free);
    g_clear_pointer(&config->exclude_drivers, g_free);
    g_clear_pointer(&config->exclude_tids, g_free);

    g_clear_pointer(&config->device, g_free);
    g_clear_pointer(&config->tab_name, g_free);
    g_clear_pointer(&config->device_id, g_free);
    g_clear_pointer(&config->baud, g_free);
    g_clear_pointer(&config->data_bits, g_free);
    g_clear_pointer(&config->stop_bits, g_free);
    g_clear_pointer(&config->parity, g_free);
    g_clear_pointer(&config->flow, g_free);
    g_clear_pointer(&config->line_ending, g_free);
    g_clear_pointer(&config->timestamp_format, g_free);
    g_clear_pointer(&config->log_directory, g_free);
    g_clear_pointer(&config->log_file, g_free);
    for (guint index = 0; index < TIO_GUI_QUICK_BUTTON_COUNT; ++index) {
        g_clear_pointer(&config->quick_labels[index], g_free);
        g_clear_pointer(&config->quick_payloads[index], g_free);
    }
}
