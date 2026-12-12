/* SPDX-License-Identifier: GPL-3.0-only */
#include <gio/gio.h>
#include <stddef.h>
#include "workspace_profile_json.h"
#include "quick_groups.h"
#include "serial_options.h"

typedef struct { const char *key; gsize offset; const char *allowed; } StringField;
#define SF(member, allowed) {#member, G_STRUCT_OFFSET(TioSessionConfig, member), allowed}
static const StringField strings[] = {
    SF(rs485_config, NULL), SF(baud, NULL), SF(data_bits, "5|6|7|8"), SF(stop_bits, "1|2"),
    SF(parity, "none|even|odd|mark|space"), SF(flow, "none|hard|soft"),
    SF(line_ending, "none|lf|cr|crlf"), SF(timestamp_format, "24hour|24hour-start|24hour-delta|iso8601|epoch")
};
typedef struct { const char *key; gsize offset; guint maximum; } NumberField;
#define NF(member, max) {#member, G_STRUCT_OFFSET(TioSessionConfig, member), max}
static const NumberField numbers[] = {
    NF(dtr_default, 2), NF(rts_default, 2), NF(line_pulse_ms, 10000), NF(auto_connect, 2),
    NF(capture_part_mb, 128), NF(capture_part_seconds, 86400),
    NF(capture_keep_files, 1000), NF(capture_disk_mb, 1048576),
    NF(timed_interval_ms, 3600000), NF(timed_count, 1000000),
    NF(output_delay, 10000), NF(output_line_delay, 10000),
    NF(log_rotate_mb, 50), NF(log_rotate_seconds, 86400), NF(log_keep_files, 1000)
};
static const NumberField booleans[] = {
    NF(reconnect, 1), NF(connection_notify, 1), NF(connection_sound, 1), NF(rs485, 1), NF(logging, 1),
    NF(local_echo, 1), NF(hex_output, 1), NF(timestamps, 1), NF(log_append, 1), NF(log_strip, 1)
};
#define FIELD(config, off, type) ((type *)((guint8 *)(config) + (off)))

static gboolean serial_shape(JsonObject *o)
{
    if (!o || json_object_get_size(o) != G_N_ELEMENTS(strings) + G_N_ELEMENTS(numbers) + G_N_ELEMENTS(booleans) + 1) return FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(strings); ++i) if (!json_object_has_member(o, strings[i].key)) return FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(numbers); ++i) if (!json_object_has_member(o, numbers[i].key)) return FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(booleans); ++i) if (!json_object_has_member(o, booleans[i].key)) return FALSE;
    return json_object_has_member(o, "quick_groups");
}
static gboolean allowed(const char *value, const char *list)
{
    g_auto(GStrv) options = g_strsplit(list, "|", -1);
    return g_strv_contains((const gchar *const *)options, value);
}
static gboolean valid_groups(const GPtrArray *groups, GError **error)
{
    if (!groups) return wp_invalid(error, "missing Quick Command groups");
    for (guint i = 0; i < groups->len; ++i) {
        const TioQuickGroup *group = groups->pdata[i];
        for (guint j = 0; j < group->commands->len; ++j) {
            const TioQuickCommand *command = group->commands->pdata[j];
            /* Portable input must be sendable; never import the legacy repair
             * escape hatch used solely for old local settings migration. */
            if (command->legacy || !tio_quick_command_valid(command, error)) return wp_invalid(error, "repair invalid Quick Command before sharing");
        }
    }
    return TRUE;
}
gboolean wp_serial_decode(TioSessionConfig *config, JsonObject *object, GError **error)
{
    if (!serial_shape(object)) return wp_invalid(error, "serial fields are missing or unknown");
    for (guint i = 0; i < G_N_ELEMENTS(strings); ++i) {
        const StringField *field = &strings[i];
        const char *value = wp_string(object, field->key, !strcmp(field->key, "rs485_config") ? 1024 : 32);
        if (!value || (!*value && strcmp(field->key, "rs485_config"))) return wp_invalid(error, field->key);
        if (field->allowed) { if (!allowed(value, field->allowed)) return wp_invalid(error, field->key); }
        else if (!strcmp(field->key, "baud")) {
            guint64 baud;
            for (const char *p = value; *p; ++p) if (!g_ascii_isdigit(*p)) return wp_invalid(error, "baud");
            if (!g_ascii_string_to_unsigned(value, 10, 1, G_MAXUINT32, &baud, NULL)) return wp_invalid(error, "baud");
            if (*value == '0') return wp_invalid(error, "baud must use decimal digits without leading zero");
        }
        wp_replace(FIELD(config, field->offset, gchar *), value);
    }
    for (guint i = 0; i < G_N_ELEMENTS(numbers); ++i) {
        const NumberField *field = &numbers[i];
        if (!wp_uint(object, field->key, field->maximum, FIELD(config, field->offset, guint))) return wp_invalid(error, field->key);
    }
    if (!(config->log_rotate_mb == 0 || config->log_rotate_mb == 1 || config->log_rotate_mb == 5 || config->log_rotate_mb == 10 || config->log_rotate_mb == 50) ||
        !(config->log_rotate_seconds == 0 || config->log_rotate_seconds == 3600 || config->log_rotate_seconds == 86400))
        return wp_invalid(error, "log rotation policy");
    for (guint i = 0; i < G_N_ELEMENTS(booleans); ++i) {
        const NumberField *field = &booleans[i];
        if (!wp_bool(object, field->key, FIELD(config, field->offset, gboolean))) return wp_invalid(error, field->key);
    }
    TioSessionConfig serial_check = *config; serial_check.rs485 = TRUE;
    if (config->timed_interval_ms < 100 || !tio_serial_options_validate(&serial_check, error)) return wp_invalid(error, "serial options or timed interval");
    if (!config->capture_part_mb || !config->capture_keep_files || config->capture_disk_mb < config->capture_part_mb)
        return wp_invalid(error, "capture policy requires positive part/count and disk budget at least one part");
    JsonObject *groups = wp_object(json_object_get_member(object, "quick_groups"));
    if (!groups) return wp_invalid(error, "quick_groups");
    g_autofree gchar *json = wp_object_text(groups);
    return tio_quick_groups_decode(&config->quick_groups, json, strlen(json), error) && valid_groups(config->quick_groups, error);
}
JsonObject *wp_serial_encode(const TioSessionConfig *config, GError **error)
{
    g_autoptr(JsonObject) object = json_object_new();
    for (guint i = 0; i < G_N_ELEMENTS(strings); ++i)
        wp_add_string(object, strings[i].key, *FIELD(config, strings[i].offset, gchar *));
    for (guint i = 0; i < G_N_ELEMENTS(numbers); ++i)
        json_object_set_int_member(object, numbers[i].key, *FIELD(config, numbers[i].offset, guint));
    for (guint i = 0; i < G_N_ELEMENTS(booleans); ++i)
        json_object_set_boolean_member(object, booleans[i].key, *FIELD(config, booleans[i].offset, gboolean));
    TioSessionConfig copy; tio_session_config_init(&copy); tio_session_config_copy(&copy, config);
    GPtrArray *groups = tio_quick_groups_ensure(&copy);
    g_autofree gchar *text = tio_quick_groups_encode(groups, error);
    if (text && !valid_groups(groups, error)) g_clear_pointer(&text, g_free);
    tio_session_config_clear(&copy);
    if (!text) return NULL;
    g_autoptr(JsonNode) node = wp_parse(text, strlen(text), error);
    if (!node) return NULL;
    json_object_set_member(object, "quick_groups", g_steal_pointer(&node));
    return g_steal_pointer(&object);
}
void wp_serial_apply(TioSessionConfig *destination, const TioSessionConfig *portable)
{
    for (guint i = 0; i < G_N_ELEMENTS(strings); ++i)
        wp_replace(FIELD(destination, strings[i].offset, gchar *), *FIELD(portable, strings[i].offset, gchar *));
    for (guint i = 0; i < G_N_ELEMENTS(numbers); ++i)
        *FIELD(destination, numbers[i].offset, guint) = *FIELD(portable, numbers[i].offset, guint);
    for (guint i = 0; i < G_N_ELEMENTS(booleans); ++i)
        *FIELD(destination, booleans[i].offset, gboolean) = *FIELD(portable, booleans[i].offset, gboolean);
    g_clear_pointer(&destination->quick_groups, g_ptr_array_unref);
    destination->quick_groups = tio_quick_groups_copy(portable->quick_groups);
}
