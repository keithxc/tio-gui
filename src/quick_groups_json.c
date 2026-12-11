/* SPDX-License-Identifier: GPL-3.0-only */
#include "quick_groups.h"
#include <string.h>

/* Small strict schema parser: GLib only, including Windows UCRT. No recursive
 * descent through untrusted arbitrary trees; depth is fixed by this schema.
 * Reject duplicate/unknown fields, NUL, invalid UTF-8, trailing data and overflow. */
typedef struct { const char *p, *end; } Reader;
static void space(Reader *r) { while (r->p < r->end && strchr(" \t\r\n", *r->p)) ++r->p; }
static gboolean take(Reader *r, char c)
{
    space(r); if (r->p == r->end || *r->p != c) return FALSE;
    ++r->p; return TRUE;
}
static gint hex4(Reader *r)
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
static gchar *string(Reader *r)
{
    if (!take(r, '"')) return NULL;
    GString *s = g_string_new(NULL);
    while (r->p < r->end) {
        guchar c = *r->p++;
        if (c == '"') return g_string_free(s, FALSE);
        if (c < 32) break;
        if (c != '\\') { g_string_append_c(s, c); continue; }
        if (r->p == r->end) break;
        c = *r->p++;
        if (c == 'u') {
            gint value = hex4(r);
            if (value <= 0) break;
            if (value >= 0xd800 && value <= 0xdbff) {
                if (r->end - r->p < 6 || *r->p++ != '\\' || *r->p++ != 'u') break;
                gint low = hex4(r);
                if (low < 0xdc00 || low > 0xdfff) break;
                value = 0x10000 + ((value - 0xd800) << 10) + low - 0xdc00;
            } else if (value >= 0xdc00 && value <= 0xdfff) break;
            g_string_append_unichar(s, (gunichar)value); continue;
        }
        const char *esc = "\"\\/bfnrt", *decoded = "\"\\/\b\f\n\r\t";
        const char *found = strchr(esc, c);
        if (!found) break;
        g_string_append_c(s, decoded[found - esc]);
    }
    g_string_free(s, TRUE); return NULL;
}
static gboolean number(Reader *r, guint *value)
{
    space(r);
    if (r->p == r->end || !g_ascii_isdigit(*r->p)) return FALSE;
    gboolean zero = *r->p == '0';
    guint n = 0, digits = 0;
    while (r->p < r->end && g_ascii_isdigit(*r->p)) {
        guint digit = *r->p++ - '0';
        if (++digits > 10 || (zero && digits > 1) || n > (G_MAXUINT - digit) / 10) return FALSE;
        n = n * 10 + digit;
    }
    *value = n; return TRUE;
}
static gboolean command(Reader *r, TioQuickGroup *group)
{
    TioQuickCommand c = {0};
    guint fields = 0;
    gboolean ok = FALSE;
    if (!take(r, '{')) return FALSE;
    do {
        g_autofree gchar *key = string(r);
        if (!key || !take(r, ':')) goto done;
        const char *keys[] = {"label", "payload", "mode", "ending", "crc", "delay", "color", "legacy"};
        guint k;
        for (k = 0; k < G_N_ELEMENTS(keys); ++k) if (!strcmp(key, keys[k])) break;
        if (k == G_N_ELEMENTS(keys) || (fields & (1u << k))) goto done;
        fields |= 1u << k;
        if (k < 2) {
            gchar **dest = k ? &c.payload : &c.label;
            if (!(*dest = string(r))) goto done;
        } else {
            guint *dest[] = {&c.mode, &c.ending, &c.crc, &c.delay, &c.color, &c.legacy};
            if (!number(r, dest[k - 2])) goto done;
        }
    } while (take(r, ','));
    if ((fields & 63) != 63 || !take(r, '}')) goto done;
    ok = tio_quick_command_set(group, group->commands->len, &c, NULL);
done:
    g_free(c.label); g_free(c.payload); return ok;
}
static gboolean commands(Reader *r, TioQuickGroup *group)
{
    if (!take(r, '[')) return FALSE;
    if (take(r, ']')) return TRUE;
    do { if (!command(r, group)) return FALSE; } while (take(r, ','));
    return take(r, ']');
}
static gboolean group(Reader *r, GPtrArray *groups)
{
    /* Temporary group allows name and commands in either order. */
    g_autoptr(GPtrArray) temp = tio_quick_groups_new();
    TioQuickGroup *g = tio_quick_group_add(temp, "temporary", NULL);
    g_autofree gchar *name = NULL;
    guint fields = 0;
    if (!take(r, '{')) return FALSE;
    do {
        g_autofree gchar *key = string(r);
        if (!key || !take(r, ':')) return FALSE;
        if (!strcmp(key, "name") && !(fields & 1)) {
            fields |= 1; if (!(name = string(r))) return FALSE;
        } else if (!strcmp(key, "commands") && !(fields & 2)) {
            fields |= 2; if (!commands(r, g)) return FALSE;
        } else return FALSE;
    } while (take(r, ','));
    if (fields != 3 || !take(r, '}')) return FALSE;
    TioQuickGroup *dest = tio_quick_group_add(groups, name, NULL);
    if (!dest) return FALSE;
    g_ptr_array_unref(dest->commands); dest->commands = g_ptr_array_ref(g->commands);
    return TRUE;
}
gboolean tio_quick_groups_decode(GPtrArray **groups, const char *json, gsize length, GError **error)
{
    g_autoptr(GPtrArray) parsed = tio_quick_groups_new();
    g_autofree gchar *key = NULL;
    if (!json || length > TIO_QUICK_JSON_MAX || memchr(json, 0, length) ||
        !g_utf8_validate(json, length, NULL)) goto invalid;
    Reader r = {json, json + length};
    /* Versioned envelope, field order independent. */
    guint fields = 0;
    if (!take(&r, '{')) goto invalid;
    do {
        g_clear_pointer(&key, g_free); key = string(&r);
        if (!key || !take(&r, ':')) goto invalid;
        if (!strcmp(key, "version") && !(fields & 1)) {
            guint version; fields |= 1;
            if (!number(&r, &version) || version != 1) goto invalid;
        } else if (!strcmp(key, "groups") && !(fields & 2)) {
            fields |= 2;
            if (!take(&r, '[')) goto invalid;
            if (!take(&r, ']')) {
                do { if (!group(&r, parsed)) goto invalid; } while (take(&r, ','));
                if (!take(&r, ']')) goto invalid;
            }
        } else goto invalid;
    } while (take(&r, ','));
    if (fields != 3 || !take(&r, '}')) goto invalid;
    space(&r); if (r.p != r.end) goto invalid;
    g_clear_pointer(groups, g_ptr_array_unref); *groups = g_steal_pointer(&parsed); return TRUE;
invalid:
    g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "Invalid command groups JSON");
    return FALSE;
}
/* Count escaped strings before allocation, including the enclosing envelope. */
static gboolean budget(const char *text, gsize *size)
{
    if (!text || *size > TIO_QUICK_JSON_MAX - 2) return FALSE;
    *size += 2;
    for (const guchar *p = (const guchar *)text; *p; ++p) {
        guint n = *p < 32 ? 6 : (*p == '"' || *p == '\\') ? 2 : 1;
        if (*size > TIO_QUICK_JSON_MAX - n) return FALSE;
        *size += n;
    }
    return TRUE;
}
static void quote(GString *s, const char *text)
{
    g_string_append_c(s, '"');
    for (const guchar *p = (const guchar *)text; *p; ++p) {
        if (*p == '"' || *p == '\\') g_string_append_c(s, '\\');
        if (*p < 32) g_string_append_printf(s, "\\u%04x", *p);
        else g_string_append_c(s, *p);
    }
    g_string_append_c(s, '"');
}
gchar *tio_quick_groups_encode(const GPtrArray *groups, GError **error)
{
    GString *s = NULL;
    gsize size = strlen("{\"version\":1,\"groups\":[]}");
    if (!groups || groups->len > TIO_QUICK_GROUPS_MAX) goto invalid;
    /* Validate the original data before serializing or copying it. */
    for (guint i = 0; i < groups->len; ++i) {
        TioQuickGroup *g = groups->pdata[i];
        if (!g || !g->name || !*g->name || strlen(g->name) > TIO_QUICK_JSON_MAX ||
            !g_utf8_validate(g->name, -1, NULL) || strpbrk(g->name, "\r\n") ||
            !g->commands || g->commands->len > TIO_QUICK_COMMANDS_MAX ||
            !budget(g->name, &size)) goto invalid;
        for (guint j = 0; j < i; ++j)
            if (!strcmp(g->name, ((TioQuickGroup *)groups->pdata[j])->name)) goto invalid;
        gsize overhead = strlen("{\"name\":,\"commands\":[]}") + (i != 0);
        if (size > TIO_QUICK_JSON_MAX - overhead) goto invalid;
        size += overhead;
        for (guint k = 0; k < g->commands->len; ++k) {
            TioQuickCommand *c = g->commands->pdata[k];
            if (!tio_quick_command_storable(c, NULL) || !budget(c->label, &size) ||
                !budget(c->payload, &size)) goto invalid;
            char metadata[160];
            overhead = g_snprintf(metadata, sizeof metadata,
                "{\"label\":,\"payload\":,\"mode\":%u,\"ending\":%u,\"crc\":%u,\"delay\":%u,\"color\":%u,\"legacy\":%u}",
                c->mode, c->ending, c->crc, c->delay, c->color, c->legacy) + (k != 0);
            if (size > TIO_QUICK_JSON_MAX - overhead) goto invalid;
            size += overhead;
            if (!c->legacy && !tio_quick_command_valid(c, NULL)) goto invalid;
        }
    }
    s = g_string_sized_new(size);
    g_string_append(s, "{\"version\":1,\"groups\":[");
    for (guint i = 0; i < groups->len; ++i) {
        TioQuickGroup *g = groups->pdata[i];
        if (i) g_string_append_c(s, ',');
        g_string_append(s, "{\"name\":"); quote(s, g->name);
        g_string_append(s, ",\"commands\":[");
        for (guint k = 0; k < g->commands->len; ++k) {
            TioQuickCommand *c = g->commands->pdata[k];
            if (k) g_string_append_c(s, ',');
            g_string_append(s, "{\"label\":"); quote(s, c->label);
            g_string_append(s, ",\"payload\":"); quote(s, c->payload);
            g_string_append_printf(s, ",\"mode\":%u,\"ending\":%u,\"crc\":%u,\"delay\":%u,\"color\":%u,\"legacy\":%u}",
                c->mode, c->ending, c->crc, c->delay, c->color, c->legacy);
        }
        g_string_append(s, "]}");
    }
    g_string_append(s, "]}");
    return g_string_free(s, FALSE);
invalid:
    if (s) g_string_free(s, TRUE);
    g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "Invalid command groups or size limit exceeded");
    return NULL;
}
