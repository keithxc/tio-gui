/* SPDX-License-Identifier: GPL-3.0-only */

#include "settings_internal.h"

#include <string.h>

#define TIO_GUI_DEFAULTS_GROUP "defaults"
/* 0.2.x wrote the same fields under [session]. Read-only, for migration. */
#define TIO_GUI_LEGACY_SESSION_GROUP "session"

static void replace_string_from_key(GKeyFile *key_file,
                                    const char *group,
                                    const char *key,
                                    gchar **destination)
{
    g_autoptr(GError) error = NULL;
    gchar *value = g_key_file_get_string(key_file, group, key, &error);
    if (error == NULL && value != NULL && value[0] != '\0') {
        g_free(*destination);
        *destination = value;
    } else {
        g_free(value);
    }
}

/* Quick-button labels and log filenames are allowed to be empty, so they need
   a setter that does not treat "" as "keep the default". */
static void replace_optional_string_from_key(GKeyFile *key_file,
                                             const char *group,
                                             const char *key,
                                             gchar **destination)
{
    g_autoptr(GError) error = NULL;
    gchar *value = g_key_file_get_string(key_file, group, key, &error);
    if (error == NULL && value != NULL) {
        g_free(*destination);
        *destination = value;
    } else {
        g_free(value);
    }
}

static void replace_boolean_from_key(GKeyFile *key_file,
                                     const char *group,
                                     const char *key,
                                     gboolean *destination)
{
    g_autoptr(GError) error = NULL;
    gboolean value = g_key_file_get_boolean(key_file, group, key, &error);
    if (error == NULL) {
        *destination = value;
    }
}

static void replace_uint_from_key(GKeyFile *key_file,
                                  const char *group,
                                  const char *key,
                                  guint *destination,
                                  guint maximum)
{
    g_autoptr(GError) error = NULL;
    gint value = g_key_file_get_integer(key_file, group, key, &error);
    if (error == NULL && value >= 0 && (guint)value <= maximum) {
        *destination = (guint)value;
    }
}

static void session_config_read(GKeyFile *key_file,
                                const char *group,
                                TioSessionConfig *config)
{
    replace_string_from_key(key_file, group, "device", &config->device);
    replace_string_from_key(key_file, group, "tab-name", &config->tab_name);
    replace_string_from_key(key_file, group, "device-id", &config->device_id);
    replace_string_from_key(key_file, group, "baud", &config->baud);
    replace_string_from_key(key_file, group, "data-bits", &config->data_bits);
    replace_string_from_key(key_file, group, "stop-bits", &config->stop_bits);
    replace_string_from_key(key_file, group, "parity", &config->parity);
    replace_string_from_key(key_file, group, "flow", &config->flow);
    replace_string_from_key(key_file, group, "line-ending", &config->line_ending);
    replace_uint_from_key(key_file, group, "capture-part-mb", &config->capture_part_mb, 128);
    replace_uint_from_key(key_file, group, "capture-part-seconds", &config->capture_part_seconds, 86400);
    replace_uint_from_key(key_file, group, "capture-keep-files", &config->capture_keep_files, 1000);
    replace_uint_from_key(key_file, group, "capture-disk-mb", &config->capture_disk_mb, 1048576);
    replace_boolean_from_key(key_file, group, "reconnect", &config->reconnect);
    replace_boolean_from_key(key_file, group, "connection-notify", &config->connection_notify);
    replace_boolean_from_key(key_file, group, "connection-sound", &config->connection_sound);
    replace_uint_from_key(key_file, group, "auto-connect", &config->auto_connect, 2);
    replace_optional_string_from_key(key_file, group, "exclude-devices", &config->exclude_devices);
    replace_optional_string_from_key(key_file, group, "exclude-drivers", &config->exclude_drivers);
    replace_optional_string_from_key(key_file, group, "exclude-tids", &config->exclude_tids);
    replace_uint_from_key(key_file, group, "dtr-default", &config->dtr_default, 2);
    replace_uint_from_key(key_file, group, "rts-default", &config->rts_default, 2);
    replace_uint_from_key(key_file, group, "line-pulse-ms", &config->line_pulse_ms, 10000);
    replace_boolean_from_key(key_file, group, "rs485", &config->rs485);
    replace_optional_string_from_key(key_file, group, "rs485-config", &config->rs485_config);
    replace_boolean_from_key(key_file, group, "local-echo", &config->local_echo);
    replace_boolean_from_key(key_file, group, "hex-output", &config->hex_output);
    replace_boolean_from_key(key_file, group, "timestamps", &config->timestamps);
    replace_string_from_key(key_file, group, "timestamp-format", &config->timestamp_format);
    replace_uint_from_key(key_file, group, "output-delay", &config->output_delay, 10000);
    replace_uint_from_key(key_file,
                          group,
                          "output-line-delay",
                          &config->output_line_delay,
                          10000);
    replace_boolean_from_key(key_file, group, "logging", &config->logging);
    replace_string_from_key(key_file, group, "log-directory", &config->log_directory);
    replace_optional_string_from_key(key_file, group, "log-file", &config->log_file);
    replace_boolean_from_key(key_file, group, "log-append", &config->log_append);
    replace_boolean_from_key(key_file, group, "log-strip", &config->log_strip);
    for (guint index = 0; index < TIO_GUI_QUICK_BUTTON_COUNT; ++index) {
        g_autofree gchar *label_key = g_strdup_printf("label-%u", index + 1);
        g_autofree gchar *payload_key = g_strdup_printf("payload-%u", index + 1);
        g_autofree gchar *modes_key = g_strdup_printf("quick-modes-%u", index + 1);
        replace_uint_from_key(key_file, group, modes_key, &config->quick_modes[index], 1);
        g_autofree gchar *delay_key = g_strdup_printf("quick-delay-%u", index + 1);
        replace_uint_from_key(key_file, group, delay_key, &config->quick_delays[index], 60000);
        g_autofree gchar *endings_key = g_strdup_printf("quick-endings-%u", index + 1);
        replace_uint_from_key(key_file, group, endings_key, &config->quick_endings[index], 3);
        g_autofree gchar *crcs_key = g_strdup_printf("quick-crcs-%u", index + 1);
        replace_uint_from_key(key_file, group, crcs_key, &config->quick_crcs[index], 3);

        replace_optional_string_from_key(key_file,
                                         group,
                                         label_key,
                                         &config->quick_labels[index]);
        replace_optional_string_from_key(key_file,
                                         group,
                                         payload_key,
                                         &config->quick_payloads[index]);
    }
}

static void session_config_write(GKeyFile *key_file,
                                 const char *group,
                                 const TioSessionConfig *config)
{
    if (config->device != NULL) {
        g_key_file_set_string(key_file, group, "device", config->device);
    }
    if (config->device_id != NULL) {
        g_key_file_set_string(key_file, group, "device-id", config->device_id);
    }
    g_key_file_set_string(key_file, group, "tab-name", config->tab_name ? config->tab_name : "");
    g_key_file_set_string(key_file, group, "baud", config->baud);
    g_key_file_set_string(key_file, group, "data-bits", config->data_bits);
    g_key_file_set_string(key_file, group, "stop-bits", config->stop_bits);
    g_key_file_set_string(key_file, group, "parity", config->parity);
    g_key_file_set_string(key_file, group, "flow", config->flow);
    g_key_file_set_string(key_file, group, "line-ending", config->line_ending);
    g_key_file_set_integer(key_file, group, "capture-part-mb", (gint)config->capture_part_mb);
    g_key_file_set_integer(key_file, group, "capture-part-seconds", (gint)config->capture_part_seconds);
    g_key_file_set_integer(key_file, group, "capture-keep-files", (gint)config->capture_keep_files);
    g_key_file_set_integer(key_file, group, "capture-disk-mb", (gint)config->capture_disk_mb);
    g_key_file_set_boolean(key_file, group, "reconnect", config->reconnect);
    g_key_file_set_boolean(key_file, group, "connection-notify", config->connection_notify);
    g_key_file_set_boolean(key_file, group, "connection-sound", config->connection_sound);
    g_key_file_set_integer(key_file, group, "auto-connect", (gint)config->auto_connect);
    g_key_file_set_string(key_file, group, "exclude-devices", config->exclude_devices);
    g_key_file_set_string(key_file, group, "exclude-drivers", config->exclude_drivers);
    g_key_file_set_string(key_file, group, "exclude-tids", config->exclude_tids);
    g_key_file_set_integer(key_file, group, "dtr-default", (gint)config->dtr_default);
    g_key_file_set_integer(key_file, group, "rts-default", (gint)config->rts_default);
    g_key_file_set_integer(key_file, group, "line-pulse-ms", (gint)config->line_pulse_ms);
    g_key_file_set_boolean(key_file, group, "rs485", config->rs485);
    g_key_file_set_string(key_file, group, "rs485-config", config->rs485_config);
    g_key_file_set_boolean(key_file, group, "local-echo", config->local_echo);
    g_key_file_set_boolean(key_file, group, "hex-output", config->hex_output);
    g_key_file_set_boolean(key_file, group, "timestamps", config->timestamps);
    g_key_file_set_string(key_file, group, "timestamp-format", config->timestamp_format);
    g_key_file_set_integer(key_file, group, "output-delay", (gint)config->output_delay);
    g_key_file_set_integer(key_file,
                           group,
                           "output-line-delay",
                           (gint)config->output_line_delay);
    g_key_file_set_boolean(key_file, group, "logging", config->logging);
    g_key_file_set_string(key_file, group, "log-directory", config->log_directory);
    g_key_file_set_string(key_file, group, "log-file", config->log_file);
    g_key_file_set_boolean(key_file, group, "log-append", config->log_append);
    g_key_file_set_boolean(key_file, group, "log-strip", config->log_strip);
    for (guint index = 0; index < TIO_GUI_QUICK_BUTTON_COUNT; ++index) {
        g_autofree gchar *label_key = g_strdup_printf("label-%u", index + 1);
        g_autofree gchar *payload_key = g_strdup_printf("payload-%u", index + 1);
        g_autofree gchar *modes_key = g_strdup_printf("quick-modes-%u", index + 1);
        g_key_file_set_integer(key_file, group, modes_key, (gint)config->quick_modes[index]);
        g_autofree gchar *delay_key = g_strdup_printf("quick-delay-%u", index + 1);
        g_key_file_set_integer(key_file, group, delay_key, (gint)config->quick_delays[index]);
        g_autofree gchar *endings_key = g_strdup_printf("quick-endings-%u", index + 1);
        g_key_file_set_integer(key_file, group, endings_key, (gint)config->quick_endings[index]);
        g_autofree gchar *crcs_key = g_strdup_printf("quick-crcs-%u", index + 1);
        g_key_file_set_integer(key_file, group, crcs_key, (gint)config->quick_crcs[index]);

        g_key_file_set_string(key_file, group, label_key, config->quick_labels[index]);
        g_key_file_set_string(key_file, group, payload_key, config->quick_payloads[index]);
    }
}

/* config.ini written by 0.1.x spread the session over four groups. Read it once
   so an upgrade keeps the user's device, baud rate and quick buttons. */
static void session_config_read_legacy(GKeyFile *key_file, TioSessionConfig *config)
{
    replace_string_from_key(key_file, "serial", "device", &config->device);
    replace_string_from_key(key_file, "serial", "baud", &config->baud);
    replace_string_from_key(key_file, "serial", "data-bits", &config->data_bits);
    replace_string_from_key(key_file, "serial", "stop-bits", &config->stop_bits);
    replace_string_from_key(key_file, "serial", "parity", &config->parity);
    replace_string_from_key(key_file, "serial", "flow", &config->flow);
    replace_boolean_from_key(key_file, "serial", "local-echo", &config->local_echo);
    replace_boolean_from_key(key_file, "display", "timestamps", &config->timestamps);
    replace_boolean_from_key(key_file, "display", "hex-output", &config->hex_output);
    replace_boolean_from_key(key_file, "logging", "enabled", &config->logging);
    replace_string_from_key(key_file, "logging", "directory", &config->log_directory);
    for (guint index = 0; index < TIO_GUI_QUICK_BUTTON_COUNT; ++index) {
        g_autofree gchar *label_key = g_strdup_printf("label-%u", index + 1);
        g_autofree gchar *payload_key = g_strdup_printf("payload-%u", index + 1);
        replace_optional_string_from_key(key_file,
                                         "quick-buttons",
                                         label_key,
                                         &config->quick_labels[index]);
        replace_optional_string_from_key(key_file,
                                         "quick-buttons",
                                         payload_key,
                                         &config->quick_payloads[index]);
    }
}

void tio_settings_read_key_file(TioSettings *settings, GKeyFile *key_file)
{
    if (g_key_file_has_group(key_file, TIO_GUI_DEFAULTS_GROUP)) {
        session_config_read(key_file, TIO_GUI_DEFAULTS_GROUP, &settings->defaults);
    } else if (g_key_file_has_group(key_file, TIO_GUI_LEGACY_SESSION_GROUP)) {
        session_config_read(key_file, TIO_GUI_LEGACY_SESSION_GROUP, &settings->defaults);
    } else {
        session_config_read_legacy(key_file, &settings->defaults);
    }

    replace_string_from_key(key_file, "general", "language", &settings->language);
    replace_string_from_key(key_file, "general", "theme", &settings->theme);
    replace_uint_from_key(key_file, "general", "font-size", &settings->font_size, 40);
    replace_uint_from_key(key_file, "general", "native-tools-version", &settings->native_tools_version, 1);
    settings->font_size = CLAMP(settings->font_size, 6, 40);
    replace_string_from_key(key_file, "general", "active-profile", &settings->active_profile);
    replace_boolean_from_key(key_file, "general", "show-all-ttys", &settings->show_all_ttys);
    replace_boolean_from_key(key_file,
                             "general",
                             "advanced-expanded",
                             &settings->advanced_expanded);
    replace_uint_from_key(key_file, "general", "log-warning-mb", &settings->log_warning_mb, 65536);
    replace_boolean_from_key(key_file, "general", "restore-tabs", &settings->restore_tabs);
    /* 0.1.x kept these two in other groups. */
    replace_string_from_key(key_file, "display", "language", &settings->language);
    replace_boolean_from_key(key_file, "serial", "show-all-ttys", &settings->show_all_ttys);

    gsize sequence_count = 0;
    g_clear_pointer(&settings->highlight_rules, g_free);
    settings->highlight_rules = g_key_file_get_string(key_file, "analysis", "highlight-rules", NULL);
    if (!settings->highlight_rules) settings->highlight_rules = g_strdup("");
    g_auto(GStrv) sequences = g_key_file_get_string_list(key_file, "send", "sequences", &sequence_count, NULL);
    g_ptr_array_set_size(settings->sequences, 0);
    for (gsize i = 0; i < MIN(sequence_count, 100u); ++i)
        g_ptr_array_add(settings->sequences, g_strdup(sequences[i]));

    gsize history_length = 0;
    g_auto(GStrv) history =
        g_key_file_get_string_list(key_file, "send", "history", &history_length, NULL);
    for (gsize index = 0; index < history_length; ++index) {
        if (history[index][0] != '\0') {
            g_ptr_array_add(settings->history, g_strdup(history[index]));
        }
    }

    gsize group_count = 0;
    g_auto(GStrv) groups = g_key_file_get_groups(key_file, &group_count);
    for (gsize index = 0; index < group_count; ++index) {
        if (!g_str_has_prefix(groups[index], TIO_GUI_PROFILE_PREFIX)) {
            continue;
        }
        const char *name = groups[index] + strlen(TIO_GUI_PROFILE_PREFIX);
        if (name[0] == '\0') {
            continue;
        }
        TioProfile *profile = g_new0(TioProfile, 1);
        profile->name = g_strdup(name);
        tio_session_config_init(&profile->session);
        session_config_read(key_file, groups[index], &profile->session);
        g_ptr_array_add(settings->profiles, profile);
    }

    /* Read [tab:N] by index rather than by file order, so the tabs come back
       in the order they were in. */
    for (guint position = 0; position < 64; ++position) {
        g_autofree gchar *group = g_strdup_printf("%s%u", TIO_GUI_TAB_PREFIX, position);
        if (!g_key_file_has_group(key_file, group)) {
            continue;
        }
        TioSessionConfig *session = g_new0(TioSessionConfig, 1);
        tio_session_config_init(session);
        session_config_read(key_file, group, session);
        g_ptr_array_add(settings->tab_configs, session);
    }
}

gchar *tio_settings_serialize(const TioSettings *settings, gsize *length, GError **error)
{
    g_autoptr(GKeyFile) key_file = g_key_file_new();
    g_key_file_set_string(key_file, "general", "language", settings->language);
    g_key_file_set_string(key_file, "general", "theme", settings->theme);
    g_key_file_set_integer(key_file, "general", "font-size", (gint)settings->font_size);
    g_key_file_set_integer(key_file, "general", "native-tools-version", (gint)settings->native_tools_version);
    g_key_file_set_string(key_file,
                          "general",
                          "active-profile",
                          settings->active_profile != NULL ? settings->active_profile : "");
    g_key_file_set_boolean(key_file, "general", "show-all-ttys", settings->show_all_ttys);
    g_key_file_set_boolean(key_file,
                           "general",
                           "advanced-expanded",
                           settings->advanced_expanded);
    g_key_file_set_integer(key_file, "general", "log-warning-mb", (gint)settings->log_warning_mb);
    g_key_file_set_boolean(key_file, "general", "restore-tabs", settings->restore_tabs);
    session_config_write(key_file, TIO_GUI_DEFAULTS_GROUP, &settings->defaults);

    g_key_file_set_string(key_file, "analysis", "highlight-rules", settings->highlight_rules ? settings->highlight_rules : "");
    if (settings->sequences->len)
        g_key_file_set_string_list(key_file, "send", "sequences",
            (const gchar *const *)settings->sequences->pdata, settings->sequences->len);

    if (settings->history->len > 0) {
        g_key_file_set_string_list(key_file,
                                   "send",
                                   "history",
                                   (const gchar *const *)settings->history->pdata,
                                   settings->history->len);
    }

    for (guint index = 0; index < settings->profiles->len; ++index) {
        const TioProfile *profile = g_ptr_array_index(settings->profiles, index);
        g_autofree gchar *group =
            g_strconcat(TIO_GUI_PROFILE_PREFIX, profile->name, NULL);
        session_config_write(key_file, group, &profile->session);
    }

    for (guint index = 0; index < settings->tab_configs->len; ++index) {
        const TioSessionConfig *session = g_ptr_array_index(settings->tab_configs, index);
        g_autofree gchar *group = g_strdup_printf("%s%u", TIO_GUI_TAB_PREFIX, index);
        session_config_write(key_file, group, session);
    }

    return g_key_file_to_data(key_file, length, error);
}
