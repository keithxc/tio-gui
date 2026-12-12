/* SPDX-License-Identifier: GPL-3.0-only */
#include "highlight_rules.h"
#include <string.h>
/* Mark source IDs for catalogs; locale selection belongs to the UI callback. */
#define _(text) (text)

static gboolean invalid(GError **error, const char *message)
{
    g_set_error_literal(error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_INVALID_VALUE, message);
    return FALSE;
}
static void rule_free(gpointer data)
{
    TioHighlightRule *r = data;
    g_free(r->name); g_free(r->pattern); g_free(r->mode); g_free(r->swatch); g_free(r->color);
    g_clear_pointer(&r->regex, g_regex_unref); g_free(r);
}
const char *tio_highlight_swatch_color(const char *swatch, gboolean dark)
{
    /* Muted Braun hues; each light variant stays readable on warm ivory. */
    static const struct { const char *name, *light, *dark; } colors[] = {
        {"error", "#a33127", "#ef8d7c"}, {"warning", "#855500", "#ddb66c"},
        {"ok", "#386542", "#9fc69a"}, {"info", "#376478", "#95bcc6"},
        {"boot", "#6e547e", "#c2afd0"},
    };
    for (guint i = 0; i < G_N_ELEMENTS(colors); ++i)
        if (g_strcmp0(swatch, colors[i].name) == 0) return dark ? colors[i].dark : colors[i].light;
    return NULL;
}
/* A useful ERE subset, without extensions/backreferences or quantified groups.
 * Only single-character atoms may repeat; bounded PCRE execution is a second
 * guard. Limits cannot be overridden by user inline options in this mode. */
static gboolean safe_ere(const char *pattern, GError **error)
{
    gboolean bracket = FALSE, escaped = FALSE;
    char previous = 0;
    for (const char *p = pattern; *p; ++p) {
        if (escaped) {
            if (g_ascii_isalnum(*p)) return invalid(error, _("ERE escapes may only quote punctuation; backreferences and extensions are unavailable"));
            escaped = FALSE; previous = 'a'; continue;
        }
        if (*p == '\\') { escaped = TRUE; continue; }
        if (bracket) { if (*p == ']') bracket = FALSE; continue; }
        if (*p == '[') { bracket = TRUE; previous = 'a'; continue; }
        if (*p == '(' && p[1] == '?') return invalid(error, _("ERE extensions are unavailable; use ordinary groups"));
        if (*p == '*' || *p == '+' || *p == '?' || *p == '{') {
            if (!previous || strchr(")*+?{}|(^$", previous))
                return invalid(error, _("ERE repeats must follow a single character or character class, never a group or another repeat"));
            if (*p == '{') {
                char *end = NULL; guint64 low = g_ascii_strtoull(p + 1, &end, 10), high = low;
                if (end == p + 1) return invalid(error, _("ERE repeat bounds must be between 0 and 256"));
                if (*end == ',') { const char *start = end + 1; high = g_ascii_strtoull(start, &end, 10); if (end == start) high = 257; }
                if (*end != '}' || high > 256 || low > high) return invalid(error, _("ERE repeat bounds must be between 0 and 256"));
                p = end;
            }
        }
        previous = *p;
    }
    if (escaped || bracket) return invalid(error, _("Incomplete ERE escape or character class"));
    return TRUE;
}
static gboolean boolean(GKeyFile *file, const char *group, const char *key, gboolean fallback, gboolean *out, GError **error)
{
    *out = fallback;
    if (!g_key_file_has_key(file, group, key, NULL)) return TRUE;
    g_autoptr(GError) local = NULL; *out = g_key_file_get_boolean(file, group, key, &local);
    if (local) { g_propagate_error(error, g_steal_pointer(&local)); return FALSE; }
    return TRUE;
}
GPtrArray *tio_highlight_rules_parse(const char *ini, GError **error)
{
    if (!ini || strlen(ini) > TIO_HIGHLIGHT_RULES_LIMIT || !g_utf8_validate(ini, -1, NULL)) {
        invalid(error, _("Highlight rules must be valid UTF-8 and fit in 64 KiB")); return NULL;
    }
    /* GKeyFile merges repeated sections; reject ambiguous profile rules first. */
    g_autoptr(GHashTable) names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_auto(GStrv) lines = g_strsplit(ini, "\n", -1);
    for (guint i = 0; lines[i]; ++i) {
        char *line = g_strstrip(lines[i]);
        if (*line != '[') continue;
        char *close = strchr(line + 1, ']');
        if (!close) continue;
        g_autofree char *name = g_strndup(line + 1, close - line - 1);
        if (g_hash_table_contains(names, name)) { invalid(error, _("Duplicate highlight rule names are unavailable")); return NULL; }
        g_hash_table_add(names, g_steal_pointer(&name));
    }
    g_autoptr(GKeyFile) file = g_key_file_new();
    if (*ini && !g_key_file_load_from_data(file, ini, strlen(ini), G_KEY_FILE_NONE, error)) return NULL;
    gsize count = 0; g_auto(GStrv) groups = g_key_file_get_groups(file, &count);
    if (count > TIO_HIGHLIGHT_RULE_LIMIT) { invalid(error, _("At most 32 highlight rules")); return NULL; }
    g_autoptr(GPtrArray) parsed = g_ptr_array_new_with_free_func(rule_free);
    for (guint i = 0; i < count; ++i) {
        TioHighlightRule *r = g_new0(TioHighlightRule, 1); g_ptr_array_add(parsed, r);
        r->name = g_strdup(groups[i]); r->pattern = g_key_file_get_string(file, groups[i], "pattern", error);
        if (!r->pattern) return NULL;
        if (!g_str_has_prefix(groups[i], "rule:") || !groups[i][5] || !*r->pattern || strlen(r->pattern) > TIO_HIGHLIGHT_PATTERN_LIMIT) {
            invalid(error, _("Each [rule:name] needs a nonempty pattern up to 1024 bytes")); return NULL;
        }
        r->mode = g_key_file_get_string(file, groups[i], "mode", NULL);
        r->swatch = g_key_file_get_string(file, groups[i], "swatch", NULL);
        r->color = g_key_file_get_string(file, groups[i], "color", NULL);
        if (!r->mode) r->mode = g_strdup("regex");
        if (!r->swatch) r->swatch = g_strdup("custom");
        if (!tio_highlight_swatch_color(r->swatch, FALSE)) {
            GdkRGBA rgba;
            if (strcmp(r->swatch, "custom") || !r->color || !gdk_rgba_parse(&rgba, r->color)) {
                invalid(error, _("Choose Error, Warning, OK, Info, Boot or a custom color")); return NULL;
            }
        }
        if (!boolean(file, groups[i], "insensitive", TRUE, &r->insensitive, error) ||
            !boolean(file, groups[i], "bold", FALSE, &r->bold, error)) return NULL;
        g_autofree char *expression = NULL;
        if (!strcmp(r->mode, "literal")) expression = g_regex_escape_string(r->pattern, -1);
        else if (!strcmp(r->mode, "ere")) { if (!safe_ere(r->pattern, error)) return NULL; expression = g_strdup(r->pattern); }
        else if (!strcmp(r->mode, "regex")) expression = g_strdup(r->pattern);
        else { invalid(error, _("Highlight match mode must be literal, ere or regex")); return NULL; }
        g_autofree char *bounded = g_strconcat("(*LIMIT_MATCH=1000)(*LIMIT_DEPTH=100)(*LIMIT_HEAP=1024)", expression, NULL);
        r->regex = g_regex_new(bounded, G_REGEX_OPTIMIZE | (r->insensitive ? G_REGEX_CASELESS : 0), 0, error);
        if (!r->regex) return NULL;
    }
    return g_steal_pointer(&parsed);
}
gboolean tio_highlight_rules_validate(const char *ini, GError **error)
{
    g_autoptr(GPtrArray) rules = tio_highlight_rules_parse(ini, error); return rules != NULL;
}
const char *tio_highlight_rule_presets(void)
{
    return "[rule:errors]\npattern=ERROR|FAULT|PANIC\nmode=ere\nswatch=error\ninsensitive=true\nbold=true\n"
           "[rule:warnings]\npattern=WARN\nmode=literal\nswatch=warning\ninsensitive=true\nbold=true\n"
           "[rule:ready]\npattern=OK|READY|PASS\nmode=ere\nswatch=ok\ninsensitive=true\nbold=true\n";
}
