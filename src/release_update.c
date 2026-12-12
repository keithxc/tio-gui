/* SPDX-License-Identifier: GPL-3.0-only */
#include "release_update.h"
#include <json-glib/json-glib.h>
#include <string.h>

/* Compare decimal components as strings, avoiding integer overflow. Installed
 * development versions may add -suffix/+metadata after their numeric core. */
static gboolean version(const gchar *text, gboolean installed, gchar **parts)
{
    if (!text || strlen(text) > 256) return FALSE;
    if (*text == 'v') ++text;
    for (guint i = 0; i < 3; ++i) {
        const gchar *start = text;
        while (g_ascii_isdigit(*text)) ++text;
        if (text == start || (i < 2 && *text != '.')) goto invalid;
        while (start + 1 < text && *start == '0') ++start;
        parts[i] = g_strndup(start, text - start);
        if (i < 2) ++text;
    }
    if (*text && (!installed || ((*text != '-' && *text != '+') || !text[1]))) goto invalid;
    if (*text) {
        for (++text; *text; ++text)
            if (!g_ascii_isalnum(*text) && *text != '-' && *text != '.' && *text != '+') goto invalid;
    }
    return TRUE;
invalid:
    for (guint i = 0; i < 3; ++i) g_clear_pointer(&parts[i], g_free);
    return FALSE;
}

gboolean tio_release_tag_valid(const gchar *tag)
{
    gchar *parts[3] = {0};
    gboolean valid = version(tag, FALSE, parts);
    for (guint i = 0; i < 3; ++i) g_free(parts[i]);
    return valid;
}

static const gchar *string_member(JsonObject *object, const gchar *key)
{
    JsonNode *node = json_object_get_member(object, key);
    return node && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == G_TYPE_STRING
        ? json_node_get_string(node) : NULL;
}

static gboolean false_member(JsonObject *object, const gchar *key)
{
    JsonNode *node = json_object_get_member(object, key);
    return node && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == G_TYPE_BOOLEAN
        && !json_node_get_boolean(node);
}

void tio_release_clear(TioRelease *release)
{
    if (!release) return;
    g_free(release->tag); g_free(release->url); g_free(release->published);
    g_free(release->name); g_free(release->body); g_free(release->notice); g_free(release->summary);
    g_clear_pointer(&release->notices, g_hash_table_unref);
    *release = (TioRelease){0};
}

const gchar *tio_release_safe_url(const TioRelease *release)
{
    if (!release || !tio_release_tag_valid(release->tag)) return TIO_RELEASE_LATEST;
    g_autofree gchar *expected = g_strconcat(TIO_RELEASE_TAG_PREFIX, release->tag, NULL);
    return g_strcmp0(expected, release->url) == 0 ? release->url : TIO_RELEASE_LATEST;
}

gboolean tio_release_parse(const gchar *json, gssize length, TioRelease *out, GError **error)
{
    g_return_val_if_fail(out != NULL, FALSE);
    if (!json || length < -1 || (length < 0 && strlen(json) > 1024 * 1024) || length > 1024 * 1024) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Release metadata exceeds the size limit");
        return FALSE;
    }
    if (length < 0) length = strlen(json);
    if (memchr(json, 0, length) || !g_utf8_validate(json, length, NULL)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Release metadata is not UTF-8 text");
        return FALSE;
    }
    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, json, length, error)) return FALSE;
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) goto invalid;
    JsonObject *object = json_node_get_object(root);
    const gchar *tag = string_member(object, "tag_name");
    if (!tio_release_tag_valid(tag) || !false_member(object, "draft") || !false_member(object, "prerelease")) goto invalid;
    TioRelease release = {0};
    release.tag = g_strdup(tag);
    release.url = g_strdup(string_member(object, "html_url"));
    if (tio_release_safe_url(&release) != release.url) {
        g_free(release.url); release.url = g_strdup(TIO_RELEASE_LATEST);
    }
    release.published = g_strdup(string_member(object, "published_at"));
    release.name = g_strdup(string_member(object, "name"));
    release.body = g_strdup(string_member(object, "body"));
    tio_release_parse_metadata(&release);
    tio_release_clear(out); *out = release;
    return TRUE;
invalid:
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Expected a published stable release with a numeric tag");
    return FALSE;
}

gboolean tio_release_newer(const TioRelease *release, const gchar *current)
{
    gchar *latest[3] = {0}, *installed[3] = {0};
    gboolean result = FALSE;
    if (release && version(release->tag, FALSE, latest) && version(current, TRUE, installed)) {
        for (guint i = 0; i < 3; ++i) {
            gsize a = strlen(latest[i]), b = strlen(installed[i]);
            gint comparison = a == b ? strcmp(latest[i], installed[i]) : a > b ? 1 : -1;
            if (comparison) { result = comparison > 0; break; }
        }
    }
    for (guint i = 0; i < 3; ++i) { g_free(latest[i]); g_free(installed[i]); }
    return result;
}

const gchar *tio_release_notice(const TioRelease *release, const gchar *locale)
{
    if (!release) return "";
    const gchar *key = tio_release_locale_key(locale), *notice = NULL;
    if (key && release->notices) notice = g_hash_table_lookup(release->notices, key);
    if (notice && *notice) return notice;
    if (release->notice && *release->notice) return release->notice;
    if (release->notices) notice = g_hash_table_lookup(release->notices, "en");
    if (notice && *notice) return notice;
    return release->summary ? release->summary : "";
}

gboolean tio_update_ignored(const TioUpdateCache *cache)
{
    return cache && cache->release.level != TIO_RELEASE_CRITICAL && cache->release.tag &&
        cache->ignored_tag && g_str_equal(cache->release.tag, cache->ignored_tag);
}

gboolean tio_update_ignore(TioUpdateCache *cache)
{
    if (!cache || cache->release.level == TIO_RELEASE_CRITICAL || !tio_release_tag_valid(cache->release.tag)) return FALSE;
    g_free(cache->ignored_tag); cache->ignored_tag = g_strdup(cache->release.tag);
    return TRUE;
}

void tio_update_restore(TioUpdateCache *cache)
{
    if (cache) g_clear_pointer(&cache->ignored_tag, g_free);
}
