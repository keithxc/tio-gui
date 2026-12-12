/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "release_update.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <string.h>
#ifdef G_OS_WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

void tio_update_cache_init(TioUpdateCache *cache)
{
    *cache = (TioUpdateCache){.auto_check_updates = TRUE};
}

void tio_update_cache_clear(TioUpdateCache *cache)
{
    tio_release_clear(&cache->release);
    g_free(cache->etag); g_free(cache->ignored_tag); g_free(cache->settings_path);
    *cache = (TioUpdateCache){0};
}

void tio_update_cache_set_settings_path(TioUpdateCache *cache, const gchar *path)
{
    gchar *copy = g_strdup(path);
    g_free(cache->settings_path); cache->settings_path = copy;
}

gchar *tio_update_cache_path(const TioUpdateCache *cache)
{
    const gchar *override = cache && cache->settings_path ? cache->settings_path : g_getenv("TIO_GUI_SETTINGS_PATH");
    if (override && *override) {
        g_autofree gchar *directory = g_path_get_dirname(override);
        return g_build_filename(directory, "update-cache.json", NULL);
    }
    return g_build_filename(g_get_user_config_dir(), "tio-gui", "update-cache.json", NULL);
}

static JsonNode *typed(JsonObject *object, const gchar *key, GType type)
{
    JsonNode *node = json_object_get_member(object, key);
    return node && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == type ? node : NULL;
}

static const gchar *string(JsonObject *object, const gchar *key)
{
    JsonNode *node = typed(object, key, G_TYPE_STRING);
    return node ? json_node_get_string(node) : NULL;
}

static gboolean safe_etag(const gchar *text)
{
    if (!text || strlen(text) > 1024) return FALSE;
    for (const gchar *p = text; *p; ++p) if ((guchar)*p < 32 || (guchar)*p == 127) return FALSE;
    return TRUE;
}

/* Read the opened regular file in bounded chunks; a size check followed by
 * g_file_get_contents would race a growing or replaced cache. */
static gchar *read_cache(const gchar *path, gsize *length)
{
    int flags = O_RDONLY;
#ifdef G_OS_WIN32
    flags |= O_BINARY;
#else
    flags |= O_NONBLOCK | O_CLOEXEC;
#endif
    int fd = g_open(path, flags, 0);
    if (fd < 0) return NULL;
#ifdef G_OS_WIN32
    struct _stat64 info;
    gboolean regular = _fstat64(fd, &info) == 0 && (info.st_mode & _S_IFMT) == _S_IFREG;
    FILE *input = _fdopen(fd, "rb");
#else
    struct stat info;
    gboolean regular = fstat(fd, &info) == 0 && S_ISREG(info.st_mode);
    FILE *input = fdopen(fd, "rb");
#endif
    if (!input) {
#ifdef G_OS_WIN32
        _close(fd);
#else
        close(fd);
#endif
        return NULL;
    }
    g_autoptr(GString) data = g_string_new(NULL);
    gboolean ok = regular && info.st_size >= 0 && info.st_size <= 2 * 1024 * 1024;
    gchar block[16384];
    while (ok) {
        gsize count = fread(block, 1, sizeof block, input);
        if (!count) { ok = !ferror(input); break; }
        if (data->len + count > 2 * 1024 * 1024 || memchr(block, 0, count)) { ok = FALSE; break; }
        g_string_append_len(data, block, count);
    }
    fclose(input);
    if (!ok) return NULL;
    *length = data->len;
    return g_string_free(g_steal_pointer(&data), FALSE);
}

void tio_update_cache_load(TioUpdateCache *cache)
{
    g_autofree gchar *path = tio_update_cache_path(cache);
    gchar *settings_path = g_steal_pointer(&cache->settings_path);
    tio_update_cache_clear(cache); tio_update_cache_init(cache); cache->settings_path = settings_path;
    gsize length;
    g_autofree gchar *data = read_cache(path, &length);
    if (!data) return;
    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, data, length, NULL)) return;
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return;
    JsonObject *object = json_node_get_object(root);
    JsonNode *schema = typed(object, "schema_version", G_TYPE_INT64);
    JsonNode *automatic = typed(object, "auto_check_updates", G_TYPE_BOOLEAN);
    JsonNode *time = typed(object, "last_check_unix", G_TYPE_INT64);
    if (!schema || json_node_get_int(schema) != 1 || !automatic || !time || json_node_get_int(time) < 0) return;
    TioUpdateCache loaded; tio_update_cache_init(&loaded);
    loaded.auto_check_updates = json_node_get_boolean(automatic);
    loaded.last_check_unix = json_node_get_int(time);
    JsonNode *release = json_object_get_member(object, "release");
    if (release && !JSON_NODE_HOLDS_NULL(release)) {
        if (!JSON_NODE_HOLDS_OBJECT(release)) goto invalid;
        g_autoptr(JsonGenerator) generator = json_generator_new();
        json_generator_set_root(generator, release);
        g_autofree gchar *json = json_generator_to_data(generator, NULL);
        if (!tio_release_parse(json, -1, &loaded.release, NULL)) goto invalid;
    }
    const gchar *etag = string(object, "etag");
    if (safe_etag(etag)) loaded.etag = g_strdup(etag);
    const gchar *ignored = string(object, "ignored_tag");
    if (tio_release_tag_valid(ignored)) loaded.ignored_tag = g_strdup(ignored);
    if (loaded.release.level == TIO_RELEASE_CRITICAL) tio_update_restore(&loaded);
    loaded.settings_path = g_steal_pointer(&cache->settings_path);
    tio_update_cache_clear(cache); *cache = loaded;
    return;
invalid:
    tio_update_cache_clear(&loaded);
}

static void add_string(JsonBuilder *builder, const gchar *key, const gchar *value)
{
    json_builder_set_member_name(builder, key);
    if (value) json_builder_add_string_value(builder, value); else json_builder_add_null_value(builder);
}

gboolean tio_update_cache_save(const TioUpdateCache *cache, GError **error)
{
    if (cache->last_check_unix < 0 || (cache->release.tag && !tio_release_tag_valid(cache->release.tag))) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Invalid update cache state");
        return FALSE;
    }
    g_autoptr(JsonBuilder) builder = json_builder_new();
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "schema_version"); json_builder_add_int_value(builder, 1);
    json_builder_set_member_name(builder, "auto_check_updates"); json_builder_add_boolean_value(builder, cache->auto_check_updates);
    json_builder_set_member_name(builder, "last_check_unix"); json_builder_add_int_value(builder, cache->last_check_unix);
    add_string(builder, "etag", safe_etag(cache->etag) ? cache->etag : NULL);
    add_string(builder, "ignored_tag", cache->release.level == TIO_RELEASE_CRITICAL ? NULL : cache->ignored_tag);
    json_builder_set_member_name(builder, "release");
    if (!cache->release.tag) json_builder_add_null_value(builder);
    else {
        json_builder_begin_object(builder);
        add_string(builder, "tag_name", cache->release.tag);
        add_string(builder, "html_url", tio_release_safe_url(&cache->release));
        add_string(builder, "published_at", cache->release.published);
        add_string(builder, "name", cache->release.name);
        add_string(builder, "body", cache->release.body);
        json_builder_set_member_name(builder, "draft"); json_builder_add_boolean_value(builder, FALSE);
        json_builder_set_member_name(builder, "prerelease"); json_builder_add_boolean_value(builder, FALSE);
        json_builder_end_object(builder);
    }
    json_builder_end_object(builder);
    g_autoptr(JsonNode) root = json_builder_get_root(builder);
    g_autoptr(JsonGenerator) generator = json_generator_new();
    json_generator_set_root(generator, root);
    gsize length;
    g_autofree gchar *data = json_generator_to_data(generator, &length);
    if (length > 2 * 1024 * 1024) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Update cache exceeds the size limit"); return FALSE;
    }
    g_autofree gchar *path = tio_update_cache_path(cache);
    g_autofree gchar *directory = g_path_get_dirname(path);
    if (g_mkdir_with_parents(directory, 0700)) {
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "Cannot create update cache directory: %s", g_strerror(errno));
        return FALSE;
    }
    return g_file_set_contents_full(path, data, length, G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE, 0600, error);
}
