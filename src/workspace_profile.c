/* SPDX-License-Identifier: GPL-3.0-only */
#include <gio/gio.h>
#include "workspace_profile_json.h"
#include "settings_internal.h"
#include "quick_groups.h"
#include "sequence.h"
#include "highlight_rules.h"
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#else
#include "ui_language.h"
#endif

static const char *const root_keys[] = {"schema_version", "defaults", "profiles", "sessions", "sequences", "highlight_rules"};
static gboolean decode_settings(TioSettings *loaded, JsonObject *root, GError **error)
{
    guint version;
    if (!wp_shape(root, root_keys, G_N_ELEMENTS(root_keys)) ||
        !wp_uint(root, "schema_version", 1, &version) || version != 1)
        return wp_invalid(error, "unsupported schema_version or unknown root fields");
    JsonObject *defaults = wp_object(json_object_get_member(root, "defaults"));
    if (!wp_serial_decode(&loaded->defaults, defaults, error)) return FALSE;
    JsonArray *profiles = wp_array(json_object_get_member(root, "profiles"), TIO_SETTINGS_PROFILES);
    if (!profiles) return wp_invalid(error, "profiles limit");
    const char *const keys[] = {"name", "serial"};
    for (guint i = 0; i < json_array_get_length(profiles); ++i) {
        JsonObject *object = wp_object(json_array_get_element(profiles, i));
        if (!wp_shape(object, keys, G_N_ELEMENTS(keys))) return wp_invalid(error, "profile fields");
        const char *name = wp_string(object, "name", 256);
        if (!wp_name(name) || tio_settings_find_profile(loaded, name)) return wp_invalid(error, "invalid or duplicate profile name");
        TioSessionConfig serial; tio_session_config_init(&serial);
        gboolean valid = wp_serial_decode(&serial, wp_object(json_object_get_member(object, "serial")), error);
        if (valid) tio_settings_store_profile(loaded, name, &serial);
        tio_session_config_clear(&serial);
        if (!valid) return FALSE;
    }
    JsonArray *sessions = wp_array(json_object_get_member(root, "sessions"), TIO_SETTINGS_TABS);
    if (!sessions) return wp_invalid(error, "sessions limit");
    for (guint i = 0; i < json_array_get_length(sessions); ++i) {
        JsonObject *object = wp_object(json_array_get_element(sessions, i));
        if (!wp_shape(object, keys, G_N_ELEMENTS(keys))) return wp_invalid(error, "session fields");
        const char *name = wp_string(object, "name", 256);
        if (!name || strpbrk(name, "\r\n")) return wp_invalid(error, "session name");
        TioSessionConfig serial; tio_session_config_init(&serial);
        gboolean valid = wp_serial_decode(&serial, wp_object(json_object_get_member(object, "serial")), error);
        if (valid) { wp_replace(&serial.tab_name, name); wp_replace(&serial.log_directory, ""); tio_settings_add_tab(loaded, &serial); }
        tio_session_config_clear(&serial);
        if (!valid) return FALSE;
    }
    if (!wp_sequences_decode(loaded->sequences, wp_array(json_object_get_member(root, "sequences"), TIO_SETTINGS_SEQUENCES), error)) return FALSE;
    const char *rules = wp_string(root, "highlight_rules", 65536);
    if (!rules || !tio_highlight_rules_validate(rules, error)) return wp_invalid(error, "highlight rules");
    wp_replace(&loaded->highlight_rules, rules);
    /* These structs are an in-memory interchange model, never a settings file.
     * Remove initializer paths as well to keep accidental later use harmless. */
    wp_replace(&loaded->defaults.log_directory, "");
    for (guint i = 0; i < loaded->profiles->len; ++i)
        wp_replace(&((TioProfile *)loaded->profiles->pdata[i])->session.log_directory, "");
    return TRUE;
}
gboolean tio_workspace_profile_decode(TioSettings *portable, const char *json, gsize length, GError **error)
{
    g_autoptr(JsonNode) node = wp_parse(json, length, error);
    if (!node) return FALSE;
    TioSettings loaded; tio_settings_init(&loaded);
    gboolean ok = decode_settings(&loaded, wp_object(node), error);
    if (ok) { tio_settings_clear(portable); *portable = loaded; }
    else tio_settings_clear(&loaded);
    return ok;
}
gchar *tio_workspace_profile_encode(const TioSettings *settings, GError **error)
{
    if (!settings || !settings->profiles || !settings->tab_configs || !settings->sequences ||
        settings->profiles->len > TIO_SETTINGS_PROFILES || settings->tab_configs->len > TIO_SETTINGS_TABS ||
        settings->sequences->len > TIO_SETTINGS_SEQUENCES) { wp_invalid(error, "collection limit"); return NULL; }
    g_autoptr(JsonObject) root = json_object_new();
    json_object_set_int_member(root, "schema_version", 1);
    JsonObject *defaults = wp_serial_encode(&settings->defaults, error);
    if (!defaults) return NULL;
    json_object_set_object_member(root, "defaults", defaults);
    JsonArray *profiles = json_array_new(); json_object_set_array_member(root, "profiles", profiles);
    for (guint i = 0; i < settings->profiles->len; ++i) {
        const TioProfile *profile = settings->profiles->pdata[i];
        JsonObject *serial = wp_serial_encode(&profile->session, error);
        if (!serial) return NULL;
        JsonObject *object = json_object_new();
        wp_add_string(object, "name", profile->name);
        json_object_set_object_member(object, "serial", serial);
        json_array_add_object_element(profiles, object);
    }
    JsonArray *sessions = json_array_new(); json_object_set_array_member(root, "sessions", sessions);
    for (guint i = 0; i < settings->tab_configs->len; ++i) {
        const TioSessionConfig *config = settings->tab_configs->pdata[i];
        JsonObject *serial = wp_serial_encode(config, error);
        if (!serial) return NULL;
        JsonObject *object = json_object_new(); wp_add_string(object, "name", config->tab_name);
        json_object_set_object_member(object, "serial", serial); json_array_add_object_element(sessions, object);
    }
    JsonArray *sequences = wp_sequences_encode(settings->sequences, error);
    if (!sequences) return NULL;
    json_object_set_array_member(root, "sequences", sequences);
    wp_add_string(root, "highlight_rules", settings->highlight_rules);
    gchar *text = wp_object_text(root);
    /* The same strict schema is enforced for local exports and imports. */
    TioSettings check; tio_settings_init(&check);
    gboolean valid = tio_workspace_profile_decode(&check, text, strlen(text), error);
    tio_settings_clear(&check);
    if (!valid) { g_free(text); return NULL; }
    return text;
}
static gboolean clone_settings(TioSettings *copy, const TioSettings *source, GError **error)
{
    gsize length;
    g_autofree gchar *text = tio_settings_serialize(source, &length, error);
    g_autoptr(GKeyFile) file = g_key_file_new();
    if (!text || !g_key_file_load_from_data(file, text, length, G_KEY_FILE_NONE, error)) return FALSE;
    tio_settings_read_key_file(copy, file); return TRUE;
}
static void conflict(GString *summary, const char *kind, const char *name)
{
    /* Detail is bounded independently of incoming collection sizes. */
    if (summary->len < 12000) g_string_append_printf(summary, _("\n%s: %s — kept existing"), kind, name);
}
static gboolean merge_groups(TioSessionConfig *dest, const TioSessionConfig *source,
                             GString *summary, GError **error)
{
    GPtrArray *groups = tio_quick_groups_ensure(dest);
    for (guint i = 0; i < source->quick_groups->len; ++i) {
        const TioQuickGroup *incoming = source->quick_groups->pdata[i];
        gboolean exists = FALSE;
        for (guint j = 0; j < groups->len; ++j)
            if (!strcmp(((TioQuickGroup *)groups->pdata[j])->name, incoming->name)) { exists = TRUE; break; }
        if (exists) { conflict(summary, _("Quick Command group"), incoming->name); continue; }
        TioQuickGroup *added = tio_quick_group_add(groups, incoming->name, error);
        if (!added) return FALSE;
        for (guint j = 0; j < incoming->commands->len; ++j)
            if (!tio_quick_command_set(added, added->commands->len, incoming->commands->pdata[j], error)) return FALSE;
    }
    return TRUE;
}
static gboolean merge_sequences(TioSettings *dest, const TioSettings *source, GString *summary, GError **error)
{
    g_autoptr(GHashTable) names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (guint i = 0; i < dest->sequences->len; ++i) {
        const char *text = dest->sequences->pdata[i];
        TioSequence *sequence = tio_sequence_decode(text, strlen(text), error);
        if (!sequence) return FALSE;
        g_hash_table_add(names, g_strdup(sequence->name)); tio_sequence_free(sequence);
    }
    for (guint i = 0; i < source->sequences->len; ++i) {
        const char *text = source->sequences->pdata[i];
        TioSequence *sequence = tio_sequence_decode(text, strlen(text), error);
        if (!sequence) return FALSE;
        gboolean exists = g_hash_table_contains(names, sequence->name);
        if (exists) conflict(summary, _("Sequence"), sequence->name);
        else {
            g_hash_table_add(names, g_strdup(sequence->name));
            g_ptr_array_add(dest->sequences, g_strdup(text));
        }
        tio_sequence_free(sequence);
    }
    return TRUE;
}
static gboolean merge_highlights(TioSettings *dest, const TioSettings *source, GString *summary, GError **error)
{
    g_autoptr(GKeyFile) current = g_key_file_new(), incoming = g_key_file_new();
    if (*dest->highlight_rules && !g_key_file_load_from_data(current, dest->highlight_rules, -1, G_KEY_FILE_NONE, error)) return FALSE;
    if (*source->highlight_rules && !g_key_file_load_from_data(incoming, source->highlight_rules, -1, G_KEY_FILE_NONE, error)) return FALSE;
    gsize count;
    g_auto(GStrv) groups = g_key_file_get_groups(incoming, &count);
    for (gsize i = 0; i < count; ++i) {
        if (g_key_file_has_group(current, groups[i])) { conflict(summary, _("Highlight rule"), groups[i]); continue; }
        gsize nkeys;
        g_auto(GStrv) keys = g_key_file_get_keys(incoming, groups[i], &nkeys, NULL);
        for (gsize j = 0; j < nkeys; ++j) {
            g_autofree gchar *value = g_key_file_get_value(incoming, groups[i], keys[j], NULL);
            g_key_file_set_value(current, groups[i], keys[j], value);
        }
    }
    g_autofree gchar *rules = g_key_file_to_data(current, NULL, error);
    if (!rules || !tio_highlight_rules_validate(rules, error)) return FALSE;
    wp_replace(&dest->highlight_rules, rules); return TRUE;
}
gboolean tio_workspace_profile_prepare(TioSettings *candidate, const TioSettings *current,
    const TioSettings *incoming, gboolean replace, gchar **summary, GError **error)
{
    /* Validate even callers using the public in-memory API, not just decode. */
    g_autofree gchar *check = tio_workspace_profile_encode(incoming, error);
    if (!check) return FALSE;
    TioSettings next; tio_settings_init(&next);
    g_autofree gchar *serialized = NULL;
    g_autoptr(GString) details = g_string_new(replace ?
        _("Replace portable serial defaults, profiles, sessions, Quick Commands, sequences and highlight rules. Incoming sessions replace the tab layout; matching positions keep local devices and paths. An empty session list keeps the open tabs. History and appearance stay on this computer.") :
        _("Merge adds new names. Existing serial defaults and same-name profiles, Quick Command groups, sequences and highlight rules are kept. Matching session positions keep their settings and gain new Quick Command groups; additional sessions open disconnected."));
    if (!clone_settings(&next, current, error)) goto failed;
    if (replace) {
        wp_serial_apply(&next.defaults, &incoming->defaults);
        g_ptr_array_set_size(next.profiles, 0);
        g_ptr_array_set_size(next.sequences, 0);
        wp_replace(&next.highlight_rules, incoming->highlight_rules);
    } else if (!merge_groups(&next.defaults, &incoming->defaults, details, error) ||
               !merge_highlights(&next, incoming, details, error)) goto failed;
    for (guint i = 0; i < incoming->profiles->len; ++i) {
        const TioProfile *profile = incoming->profiles->pdata[i];
        TioProfile *existing = tio_settings_find_profile(&next, profile->name);
        if (existing) { conflict(details, _("Profile"), profile->name); continue; }
        TioSessionConfig local; tio_session_config_init(&local);
        TioProfile *old = tio_settings_find_profile(current, profile->name);
        if (replace && old) tio_session_config_copy(&local, &old->session);
        wp_serial_apply(&local, &profile->session);
        tio_settings_store_profile(&next, profile->name, &local);
        tio_session_config_clear(&local);
    }
    if (replace && incoming->tab_configs->len) {
        tio_settings_clear_tabs(&next);
        for (guint i = 0; i < incoming->tab_configs->len; ++i) {
            const TioSessionConfig *portable = incoming->tab_configs->pdata[i];
            TioSessionConfig session; tio_session_config_init(&session);
            if (i < current->tab_configs->len) tio_session_config_copy(&session, current->tab_configs->pdata[i]);
            wp_serial_apply(&session, portable); wp_replace(&session.tab_name, portable->tab_name);
            tio_settings_add_tab(&next, &session); tio_session_config_clear(&session);
        }
    } else {
        for (guint i = 0; i < next.tab_configs->len; ++i) {
            TioSessionConfig *tab = next.tab_configs->pdata[i];
            const TioSessionConfig *portable = i < incoming->tab_configs->len ? incoming->tab_configs->pdata[i] : &incoming->defaults;
            if (replace) wp_serial_apply(tab, portable);
            else if (!merge_groups(tab, portable, details, error)) goto failed;
        }
        for (guint i = next.tab_configs->len; i < incoming->tab_configs->len; ++i) {
            const TioSessionConfig *portable = incoming->tab_configs->pdata[i];
            TioSessionConfig session; tio_session_config_init(&session);
            wp_serial_apply(&session, portable); wp_replace(&session.tab_name, portable->tab_name);
            tio_settings_add_tab(&next, &session); tio_session_config_clear(&session);
        }
    }
    if (!merge_sequences(&next, incoming, details, error)) goto failed;
    if (next.profiles->len > TIO_SETTINGS_PROFILES || next.sequences->len > TIO_SETTINGS_SEQUENCES) {
        wp_invalid(error, "merged collection limit exceeded"); goto failed;
    }
    /* Check the full persisted snapshot before the user can choose Apply. */
    serialized = tio_settings_serialize(&next, NULL, error);
    if (!serialized) goto failed;
    if (summary) *summary = g_strdup(details->str);
    tio_settings_clear(candidate); *candidate = next; return TRUE;
failed:
    tio_settings_clear(&next); return FALSE;
}

gboolean tio_workspace_profile_copy(TioSettings *destination, const TioSettings *source, GError **error)
{
    TioSettings copy; tio_settings_init(&copy);
    if (!clone_settings(&copy, source, error)) { tio_settings_clear(&copy); return FALSE; }
    tio_settings_clear(destination); *destination = copy; return TRUE;
}
