/* SPDX-License-Identifier: GPL-3.0-only */
#include <gio/gio.h>
#include "workspace_profile_json.h"

typedef struct { const char *p, *end; guint tokens; } StrictReader;
static void skip_space(StrictReader *r)
{ while (r->p < r->end && strchr(" \t\r\n", *r->p)) ++r->p; }
static gboolean take(StrictReader *r, char c)
{
    skip_space(r); if (r->p == r->end || *r->p != c) return FALSE;
    ++r->p; return TRUE;
}
static gint hex4(StrictReader *r)
{
    if (r->end - r->p < 4) return -1;
    gint value = 0;
    for (guint i = 0; i < 4; ++i) {
        gint digit = g_ascii_xdigit_value(*r->p++);
        if (digit < 0) return -1;
        value = value * 16 + digit;
    }
    return value;
}
static gboolean strict_string(StrictReader *r)
{
    if (!take(r, '"')) return FALSE;
    while (r->p < r->end) {
        guchar c = *r->p++;
        if (c == '"') return TRUE;
        if (c < 32) return FALSE;
        if (c != '\\') continue;
        if (r->p == r->end) return FALSE;
        c = *r->p++;
        if (c != 'u') { if (!strchr("\"\\/bfnrt", c)) return FALSE; continue; }
        gint code = hex4(r);
        if (code <= 0) return FALSE; /* NUL cannot survive C string APIs. */
        if (code >= 0xd800 && code <= 0xdbff) {
            if (r->end - r->p < 6 || *r->p++ != '\\' || *r->p++ != 'u') return FALSE;
            gint low = hex4(r); if (low < 0xdc00 || low > 0xdfff) return FALSE;
        } else if (code >= 0xdc00 && code <= 0xdfff) return FALSE;
    }
    return FALSE;
}
static gboolean strict_value(StrictReader *r, guint depth)
{
    if (depth > 12 || ++r->tokens > 50000) return FALSE;
    skip_space(r); if (r->p == r->end) return FALSE;
    if (*r->p == '"') return strict_string(r);
    if (*r->p == '{' || *r->p == '[') {
        gboolean object = *r->p++ == '{'; char end = object ? '}' : ']';
        if (take(r, end)) return TRUE;
        do {
            if (object && (!strict_string(r) || !take(r, ':'))) return FALSE;
            if (!strict_value(r, depth + 1)) return FALSE;
        } while (take(r, ','));
        return take(r, end);
    }
    if (g_ascii_isdigit(*r->p)) {
        gboolean zero = *r->p++ == '0';
        if (zero && r->p < r->end && g_ascii_isdigit(*r->p)) return FALSE;
        while (r->p < r->end && g_ascii_isdigit(*r->p)) ++r->p;
        return TRUE; /* This schema deliberately contains no floating numbers. */
    }
    const char *literal = *r->p == 't' ? "true" : "false";
    gsize n = strlen(literal);
    if ((gsize)(r->end - r->p) < n || memcmp(r->p, literal, n)) return FALSE;
    r->p += n; return TRUE;
}

typedef struct { GHashTable *objects; gboolean duplicate; } DuplicateCheck;
static void member_seen(JsonParser *parser, JsonObject *object, const char *name, gpointer data)
{
    (void)parser; DuplicateCheck *check = data;
    GHashTable *keys = g_hash_table_lookup(check->objects, object);
    if (!keys) {
        keys = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        g_hash_table_insert(check->objects, object, keys);
    }
    if (!g_hash_table_add(keys, g_strdup(name))) check->duplicate = TRUE;
}
JsonNode *wp_parse(const char *text, gsize length, GError **error)
{
    if (!text || !length || length > TIO_WORKSPACE_PROFILE_BYTES ||
        memchr(text, 0, length) || !g_utf8_validate(text, length, NULL)) {
        wp_invalid(error, "choose UTF-8 JSON up to 2 MiB"); return NULL;
    }
    /* Fixed-depth strict syntax pass bounds allocation before JsonParser and
     * excludes comments, trailing commas, invalid escapes and hidden NULs. */
    StrictReader reader = {text, text + length, 0};
    gboolean strict = strict_value(&reader, 0); skip_space(&reader);
    if (!strict || reader.p != reader.end) {
        wp_invalid(error, "JSON syntax, depth, token or string limit"); return NULL;
    }
    g_autoptr(JsonParser) parser = json_parser_new();
    DuplicateCheck check = {g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL,
        (GDestroyNotify)g_hash_table_unref), FALSE};
    g_signal_connect(parser, "object-member", G_CALLBACK(member_seen), &check);
    gboolean ok = json_parser_load_from_data(parser, text, length, error);
    g_hash_table_unref(check.objects);
    if (!ok) return NULL;
    if (check.duplicate) { wp_invalid(error, "duplicate JSON member"); return NULL; }
    return json_node_copy(json_parser_get_root(parser));
}
