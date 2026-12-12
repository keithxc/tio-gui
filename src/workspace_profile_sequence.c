/* SPDX-License-Identifier: GPL-3.0-only */
#include <gio/gio.h>
#include "workspace_profile_json.h"
#include "sequence.h"

static const char *const step_keys[] = {"payload", "mode", "ending", "crc", "delay_ms",
    "expect", "expect_mode", "timeout_ms", "timeout_continue"};
static JsonObject *step_encode(const TioSequenceStep *step)
{
    JsonObject *object = json_object_new();
    wp_add_string(object, "payload", step->payload);
    json_object_set_int_member(object, "mode", step->mode);
    json_object_set_int_member(object, "ending", step->ending);
    json_object_set_int_member(object, "crc", step->crc);
    json_object_set_int_member(object, "delay_ms", step->delay_ms);
    wp_add_string(object, "expect", step->expect);
    json_object_set_int_member(object, "expect_mode", step->expect_mode);
    json_object_set_int_member(object, "timeout_ms", step->timeout_ms);
    json_object_set_boolean_member(object, "timeout_continue", step->timeout_continue);
    return object;
}
static gboolean step_decode(TioSequence *sequence, JsonObject *object)
{
    if (!wp_shape(object, step_keys, G_N_ELEMENTS(step_keys))) return FALSE;
    const char *payload = wp_string(object, "payload", 65536), *expect = wp_string(object, "expect", 8192);
    guint mode, ending, crc, delay, expect_mode, timeout;
    gboolean proceed;
    if (!payload || !expect || !wp_uint(object, "mode", 1, &mode) ||
        !wp_uint(object, "ending", 3, &ending) || !wp_uint(object, "crc", 3, &crc) ||
        !wp_uint(object, "delay_ms", 60000, &delay) || !wp_uint(object, "expect_mode", 2, &expect_mode) ||
        !wp_uint(object, "timeout_ms", 60000, &timeout) || !wp_bool(object, "timeout_continue", &proceed)) return FALSE;
    if (!expect_mode && (*expect || timeout || proceed)) return FALSE;
    tio_sequence_add(sequence, payload, mode, ending, crc, delay);
    TioSequenceStep *step = sequence->steps->pdata[sequence->steps->len - 1];
    step->expect = g_strdup(expect); step->expect_mode = expect_mode;
    step->timeout_ms = timeout; step->timeout_continue = proceed;
    return TRUE;
}
gboolean wp_sequences_decode(GPtrArray *sequences, JsonArray *array, GError **error)
{
    if (!array || json_array_get_length(array) > 100) return wp_invalid(error, "sequences limit");
    g_autoptr(GHashTable) names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    const char *const keys[] = {"name", "repeat_count", "steps"};
    for (guint i = 0; i < json_array_get_length(array); ++i) {
        JsonObject *object = wp_object(json_array_get_element(array, i));
        if (!wp_shape(object, keys, G_N_ELEMENTS(keys))) return wp_invalid(error, "sequence fields");
        const char *name = wp_string(object, "name", 256);
        guint repeat;
        if (!wp_name(name) || !g_hash_table_add(names, g_strdup(name)) ||
            !wp_uint(object, "repeat_count", 1000000, &repeat)) return wp_invalid(error, "sequence name or repeat");
        JsonArray *steps = wp_array(json_object_get_member(object, "steps"), 256);
        if (!steps || !json_array_get_length(steps)) return wp_invalid(error, "sequence steps");
        TioSequence *sequence = tio_sequence_new(name); sequence->repeat_count = repeat;
        gboolean valid = TRUE;
        for (guint s = 0; valid && s < json_array_get_length(steps); ++s)
            valid = step_decode(sequence, wp_object(json_array_get_element(steps, s)));
        if (valid) valid = tio_sequence_validate(sequence, error);
        g_autofree gchar *encoded = valid ? tio_sequence_encode(sequence, NULL) : NULL;
        tio_sequence_free(sequence);
        if (!encoded) return wp_invalid(error, "sequence payload or expect options");
        g_ptr_array_add(sequences, g_steal_pointer(&encoded));
    }
    return TRUE;
}
JsonArray *wp_sequences_encode(const GPtrArray *sequences, GError **error)
{
    g_autoptr(JsonArray) array = json_array_new();
    if (!sequences || sequences->len > 100) { wp_invalid(error, "sequences limit"); return NULL; }
    for (guint i = 0; i < sequences->len; ++i) {
        const char *text = sequences->pdata[i];
        if (!text || strlen(text) > TIO_WORKSPACE_PROFILE_BYTES) { wp_invalid(error, "sequence size"); return NULL; }
        TioSequence *sequence = tio_sequence_decode(text, strlen(text), error);
        if (!sequence) return NULL;
        JsonObject *object = json_object_new();
        wp_add_string(object, "name", sequence->name);
        json_object_set_int_member(object, "repeat_count", sequence->repeat_count);
        JsonArray *steps = json_array_new();
        for (guint s = 0; s < sequence->steps->len; ++s)
            json_array_add_object_element(steps, step_encode(sequence->steps->pdata[s]));
        json_object_set_array_member(object, "steps", steps);
        json_array_add_object_element(array, object);
        tio_sequence_free(sequence);
    }
    return g_steal_pointer(&array);
}
