/* SPDX-License-Identifier: GPL-3.0-only */

#include "settings_internal.h"
#include "quick_groups.h"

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
    g_autofree gchar *groups_json = g_key_file_get_string(key_file, group, "command-groups", NULL);
    if (groups_json) tio_quick_groups_decode(&config->quick_groups, groups_json, strlen(groups_json), NULL);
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
    guint timed_interval = config->timed_interval_ms;
    replace_uint_from_key(key_file, group, "timed-interval-ms", &timed_interval, 3600000);
    if (timed_interval >= 100) config->timed_interval_ms = timed_interval;
    replace_uint_from_key(key_file, group, "timed-count", &config->timed_count, 1000000);
    replace_uint_from_key(key_file,
                          group,
                          "output-line-delay",
                          &config->output_line_delay,
                          10000);
    replace_boolean_from_key(key_file, group, "logging", &config->logging);
    replace_string_from_key(key_file, group, "log-directory", &config->log_directory);
    replace_optional_string_from_key(key_file, group, "log-file", &config->log_file);
    replace_boolean_from_key(key_file, group, "log-append", &config->log_append);
    replace_uint_from_key(key_file, group, "log-rotate-mb", &config->log_rotate_mb, 50);
    if (config->log_rotate_mb != 1 && config->log_rotate_mb != 5 && config->log_rotate_mb != 10 && config->log_rotate_mb != 50) config->log_rotate_mb = 0;
    replace_uint_from_key(key_file, group, "log-rotate-seconds", &config->log_rotate_seconds, 86400);
    if (config->log_rotate_seconds != 3600 && config->log_rotate_seconds != 86400) config->log_rotate_seconds = 0;
    replace_uint_from_key(key_file, group, "log-keep-files", &config->log_keep_files, 1000);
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
    if (config->quick_groups) {
        g_autofree gchar *json = tio_quick_groups_encode(config->quick_groups, NULL);
        if (json) g_key_file_set_string(key_file, group, "command-groups", json);
    }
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
    g_key_file_set_integer(key_file, group, "timed-interval-ms", (gint)config->timed_interval_ms);
    g_key_file_set_integer(key_file, group, "timed-count", (gint)config->timed_count);
    g_key_file_set_integer(key_file,
                           group,
                           "output-line-delay",
                           (gint)config->output_line_delay);
    g_key_file_set_boolean(key_file, group, "logging", config->logging);
    g_key_file_set_string(key_file, group, "log-directory", config->log_directory);
    g_key_file_set_string(key_file, group, "log-file", config->log_file);
    g_key_file_set_boolean(key_file, group, "log-append", config->log_append);
    g_key_file_set_integer(key_file, group, "log-rotate-mb", (gint)config->log_rotate_mb);
    g_key_file_set_integer(key_file, group, "log-rotate-seconds", (gint)config->log_rotate_seconds);
    g_key_file_set_integer(key_file, group, "log-keep-files", (gint)config->log_keep_files);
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

    replace_boolean_from_key(key_file, "general", "crt-mouse", &settings->crt_mouse);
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
    for (gsize i = 0; i < sequence_count; ++i)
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
    for (guint position = 0; position < TIO_SETTINGS_TABS; ++position) {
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

/* Check collection sizes before allocating session objects or string lists. */
gboolean tio_settings_check_key_file(GKeyFile *file, GError **error)
{
    gsize count;
    g_auto(GStrv) groups = g_key_file_get_groups(file, &count);
    const char *keys[] = {"sequences", "history"};
    const guint limits[] = {TIO_SETTINGS_SEQUENCES, TIO_GUI_HISTORY_LIMIT};
    for (guint k = 0; k < G_N_ELEMENTS(keys); ++k) {
        g_autofree gchar *raw = g_key_file_get_value(file, "send", keys[k], NULL);
        guint count = 0;
        gboolean escaped = FALSE;
        for (const char *p = raw; p && *p; ++p) {
            if (escaped) escaped = FALSE;
            else if (*p == '\\') escaped = TRUE;
            else if (*p == ';') ++count;
        }
        if (count > limits[k]) goto invalid;
        gsize length = 0;
        g_auto(GStrv) values = g_key_file_get_string_list(file, "send", keys[k], &length, NULL);
        if (length > limits[k]) goto invalid;
    }
    for (gsize i = 0; i < count; ++i) {
        if (!g_key_file_has_key(file, groups[i], "command-groups", NULL)) continue;
        g_autofree gchar *json = g_key_file_get_string(file, groups[i], "command-groups", error);
        g_autoptr(GPtrArray) parsed = NULL;
        if (!json || !tio_quick_groups_decode(&parsed, json, strlen(json), error)) return FALSE;
    }
    guint profiles = 0;
    for (gsize i = 0; i < count; ++i) {
        if (g_str_has_prefix(groups[i], TIO_GUI_PROFILE_PREFIX) && ++profiles > TIO_SETTINGS_PROFILES)
            goto invalid;
        if (g_str_has_prefix(groups[i], TIO_GUI_TAB_PREFIX)) {
            guint64 position;
            const char *number = groups[i] + strlen(TIO_GUI_TAB_PREFIX);
            if (!g_ascii_string_to_unsigned(number, 10, 0, TIO_SETTINGS_TABS - 1, &position, NULL))
                goto invalid;
            g_autofree gchar *canonical = g_strdup_printf("%" G_GUINT64_FORMAT, position);
            if (strcmp(number, canonical)) goto invalid;
        }
    }
    return TRUE;
invalid:
    g_set_error_literal(error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_INVALID_VALUE, "Settings collection limit exceeded or invalid tab index");
    return FALSE;
}

gchar *tio_settings_serialize(const TioSettings *settings, gsize *length, GError **error)
{
    if (settings->sequences->len > TIO_SETTINGS_SEQUENCES ||
        settings->tab_configs->len > TIO_SETTINGS_TABS ||
        settings->profiles->len > TIO_SETTINGS_PROFILES ||
        settings->history->len > TIO_GUI_HISTORY_LIMIT) {
        g_set_error_literal(error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_INVALID_VALUE, "Settings collection limit exceeded");
        return NULL;
    }
    for (guint i = 0; i < settings->profiles->len; ++i) {
        TioProfile *profile = g_ptr_array_index(settings->profiles, i);
        if (!profile->name || !*profile->name || !g_utf8_validate(profile->name, -1, NULL) ||
            strpbrk(profile->name, "[]\r\n") != NULL) {
            g_set_error_literal(error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_INVALID_VALUE, "Invalid profile name");
            return NULL;
        }
    }
    /* Validate all group collections before writing any snapshot. */
    for (guint i = 0; i <= settings->profiles->len + settings->tab_configs->len; ++i) {
        const TioSessionConfig *c = i == 0 ? &settings->defaults :
            i <= settings->profiles->len ? &((TioProfile *)settings->profiles->pdata[i - 1])->session :
            settings->tab_configs->pdata[i - settings->profiles->len - 1];
        if (c->quick_groups) {
            g_autofree gchar *json = tio_quick_groups_encode(c->quick_groups, error);
            if (!json) return NULL;
        }
    }
    g_autoptr(GKeyFile) key_file = g_key_file_new();
    g_key_file_set_boolean(key_file, "general", "crt-mouse", settings->crt_mouse);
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

    gsize size = 0;
    gchar *text = g_key_file_to_data(key_file, &size, error);
    guint lines = 1;
    if (text) for (const char *p = text; *p; ++p) if (*p == '\n') ++lines;
    if (text && (size > TIO_SETTINGS_BYTES - 256 || lines > 30000)) {
        g_free(text);
        g_set_error_literal(error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_INVALID_VALUE, "Settings size limit exceeded");
        return NULL;
    }
    if (length) *length = size;
    return text;
}
