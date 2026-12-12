/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gio/gio.h>
#include <json-glib/json-glib.h>
#include <string.h>
#include "workspace_profile.h"
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#else
#include "ui_language.h"
#endif

static inline gboolean wp_invalid(GError **error, const char *detail)
{
    if (!error || !*error) g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
        _("Invalid portable workspace: %s"), _(detail));
    return FALSE;
}
static inline gboolean wp_shape(JsonObject *o, const char *const *keys, guint count)
{
    if (!o || json_object_get_size(o) != count) return FALSE;
    for (guint i = 0; i < count; ++i) if (!json_object_has_member(o, keys[i])) return FALSE;
    return TRUE;
}
static inline JsonObject *wp_object(JsonNode *n)
{ return n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL; }
static inline JsonArray *wp_array(JsonNode *n, guint limit)
{
    if (!n || !JSON_NODE_HOLDS_ARRAY(n)) return NULL;
    JsonArray *a = json_node_get_array(n);
    return json_array_get_length(a) <= limit ? a : NULL;
}
static inline const char *wp_string(JsonObject *o, const char *key, gsize limit)
{
    JsonNode *n = json_object_get_member(o, key);
    if (!n || !JSON_NODE_HOLDS_VALUE(n) || json_node_get_value_type(n) != G_TYPE_STRING) return NULL;
    const char *s = json_node_get_string(n);
    return s && strlen(s) <= limit && g_utf8_validate(s, -1, NULL) ? s : NULL;
}
static inline gboolean wp_uint(JsonObject *o, const char *key, guint limit, guint *out)
{
    JsonNode *n = json_object_get_member(o, key);
    if (!n || !JSON_NODE_HOLDS_VALUE(n) || json_node_get_value_type(n) != G_TYPE_INT64) return FALSE;
    gint64 v = json_node_get_int(n);
    if (v < 0 || (guint64)v > limit) return FALSE;
    *out = (guint)v; return TRUE;
}
static inline gboolean wp_bool(JsonObject *o, const char *key, gboolean *out)
{
    JsonNode *n = json_object_get_member(o, key);
    if (!n || !JSON_NODE_HOLDS_VALUE(n) || json_node_get_value_type(n) != G_TYPE_BOOLEAN) return FALSE;
    *out = json_node_get_boolean(n); return TRUE;
}
static inline void wp_replace(gchar **dest, const char *text)
{ gchar *copy = g_strdup(text); g_free(*dest); *dest = copy; }
static inline void wp_add_string(JsonObject *o, const char *key, const char *value)
{ json_object_set_string_member(o, key, value ? value : ""); }
static inline gchar *wp_generate(JsonNode *node)
{
    g_autoptr(JsonGenerator) generator = json_generator_new();
    json_generator_set_root(generator, node);
    return json_generator_to_data(generator, NULL);
}
static inline gchar *wp_object_text(JsonObject *object)
{
    g_autoptr(JsonNode) node = json_node_new(JSON_NODE_OBJECT);
    json_node_set_object(node, object); return wp_generate(node);
}
static inline gboolean wp_name(const char *name)
{ return name && *name && strlen(name) <= 256 && !strpbrk(name, "[]\r\n") && g_utf8_validate(name, -1, NULL); }

JsonNode *wp_parse(const char *text, gsize length, GError **error);
JsonObject *wp_serial_encode(const TioSessionConfig *config, GError **error);
gboolean wp_serial_decode(TioSessionConfig *config, JsonObject *object, GError **error);
void wp_serial_apply(TioSessionConfig *destination, const TioSessionConfig *portable);
JsonArray *wp_sequences_encode(const GPtrArray *sequences, GError **error);
gboolean wp_sequences_decode(GPtrArray *sequences, JsonArray *array, GError **error);
