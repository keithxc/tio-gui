/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <json-glib/json-glib.h>
#include <string.h>

/* v2 remains JSONL. CRC-32/ISO-HDLC protects the exact UTF-8 JSON body
 * (without the final crc32 member or newline). Each part ends with a checked
 * count and CRC of all preceding complete lines, including its header.
 * The mandatory end record detects truncation even at a record boundary.
 * Parts are independently readable; they never imply missing siblings exist. */
#define CAPTURE_END_RESERVE 160
static guint32 capture_crc_update(guint32 crc, const void *data, gsize length)
{
    const guint8 *bytes = data;
    for (gsize i = 0; i < length; ++i) {
        crc ^= bytes[i];
        for (guint bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return crc;
}
static gchar *capture_checked_line(const char *body)
{
    gsize length = strlen(body);
    guint32 crc = capture_crc_update(G_MAXUINT32, body, length) ^ G_MAXUINT32;
    return g_strdup_printf("%.*s,\"crc32\":%u}\n", (int)length - 1, body, crc);
}
static gboolean capture_json_uint(JsonObject *object, const char *name, guint64 *value)
{
    JsonNode *node = json_object_get_member(object, name);
    if (!node || !JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_INT64 ||
        json_node_get_int(node) < 0) return FALSE;
    *value = (guint64)json_node_get_int(node);
    return TRUE;
}
static gboolean capture_check_line(const char *line, JsonObject *object)
{
    guint64 expected;
    const char *marker = g_strrstr(line, ",\"crc32\":");
    if (!marker || !capture_json_uint(object, "crc32", &expected) || expected > G_MAXUINT32) return FALSE;
    /* Enforce the writer's unambiguous final member representation. */
    g_autofree gchar *suffix = g_strdup_printf(",\"crc32\":%u}", (guint)expected);
    if (strcmp(marker, suffix)) return FALSE;
    guint32 crc = capture_crc_update(G_MAXUINT32, line, (gsize)(marker - line));
    crc = capture_crc_update(crc, "}", 1) ^ G_MAXUINT32;
    return crc == expected;
}
