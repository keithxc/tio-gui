/* SPDX-License-Identifier: GPL-3.0-only */
#include "release_update.h"
#include <string.h>

const gchar *tio_release_locale_key(const gchar *locale)
{
    if (!locale || !*locale) return NULL;
    g_autofree gchar *key = g_ascii_strdown(locale, -1);
    for (gchar *p = key; *p; ++p) {
        if (*p == '-') *p = '_';
        if (*p == '.' || *p == '@') { *p = 0; break; }
    }
    if (g_str_equal(key, "zh_tw") || g_str_equal(key, "zh_hk") || g_str_equal(key, "zh_hant")) return "zh_TW";
    if (g_str_equal(key, "zh_cn") || g_str_equal(key, "zh_sg") || g_str_equal(key, "zh") || g_str_equal(key, "zh_hans")) return "zh_CN";
    const gchar *languages[] = {"en", "ja", "ko", "de"};
    for (guint i = 0; i < G_N_ELEMENTS(languages); ++i)
        if (g_str_has_prefix(key, languages[i]) && (!key[2] || key[2] == '_')) return languages[i];
    return NULL;
}

/* Advisories are plain text. Collapse whitespace and strip control characters;
 * never hand remote markup to a toolkit's markup parser. */
static gchar *tidy(const gchar *text)
{
    g_autoptr(GString) result = g_string_new(NULL);
    gboolean space = FALSE;
    for (const gchar *p = text ? text : ""; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (g_unichar_isspace(c)) { space = result->len > 0; continue; }
        if (g_unichar_iscntrl(c)) continue;
        if (space) g_string_append_c(result, ' ');
        space = FALSE;
        g_string_append_unichar(result, c);
        if (result->len >= 1600) break;
    }
    return g_string_free(g_steal_pointer(&result), FALSE);
}

static void apply(TioRelease *release, const gchar *raw_key, const gchar *raw_value, gboolean *level_set)
{
    g_autofree gchar *key = g_ascii_strdown(raw_key, -1);
    g_strstrip(key);
    g_autofree gchar *value = tidy(raw_value);
    if (g_str_equal(key, "level")) {
        if (g_ascii_strcasecmp(value, "critical") == 0) { release->level = TIO_RELEASE_CRITICAL; *level_set = TRUE; }
        else if (g_ascii_strcasecmp(value, "recommended") == 0) { release->level = TIO_RELEASE_RECOMMENDED; *level_set = TRUE; }
        else if (g_ascii_strcasecmp(value, "optional") == 0) { release->level = TIO_RELEASE_OPTIONAL; *level_set = TRUE; }
    } else if (g_str_equal(key, "notice") && *value) {
        g_free(release->notice); release->notice = g_steal_pointer(&value);
    } else if ((g_str_has_prefix(key, "notice.") || g_str_has_prefix(key, "notice-")) && *value) {
        const gchar *locale = tio_release_locale_key(key + 7);
        if (locale) g_hash_table_replace(release->notices, g_strdup(locale), g_steal_pointer(&value));
    }
}

static void fields(TioRelease *release, const gchar *payload, gboolean single, gboolean *level_set)
{
    g_auto(GStrv) lines = g_strsplit_set(payload, single ? ";\n\r" : "\n\r", -1);
    for (guint i = 0; lines[i]; ++i) {
        gchar *separator = strpbrk(lines[i], ":=");
        if (!separator) continue;
        *separator = 0;
        apply(release, lines[i], separator + 1, level_set);
    }
}

static void comment(TioRelease *release, const gchar *text, gboolean *level_set)
{
    g_autofree gchar *copy = g_strdup(text);
    g_strstrip(copy);
    g_autofree gchar *lower = g_ascii_strdown(copy, -1);
    const gchar *prefixes[] = {"tio-gui-update"};
    for (guint i = 0; i < G_N_ELEMENTS(prefixes); ++i) {
        gsize n = strlen(prefixes[i]);
        if (!g_str_has_prefix(lower, prefixes[i])) continue;
        if (lower[n] == '-' && (g_str_has_prefix(lower + n + 1, "level:") || g_str_has_prefix(lower + n + 1, "notice")))
            fields(release, copy + n + 1, FALSE, level_set);
        else if (!lower[n] || lower[n] == ':' || g_ascii_isspace(lower[n]))
            fields(release, copy + n + (lower[n] == ':'), lower[n] == ':', level_set);
        return;
    }
}

static gchar *summary_line(const gchar *text)
{
    /* A summary is short. Bound inline Markdown work even for adversarial runs
     * of unmatched '['/'<' in a release body's very long first line. */
    const gchar *end = text;
    for (guint i = 0; i < 1600 && *end; ++i) end = g_utf8_next_char(end);
    g_autofree gchar *copy = g_strndup(text, end - text);
    gchar *line = g_strstrip(copy);
    if (!*line || *line == '#' || *line == '<' || *line == '|' ||
        g_str_has_prefix(line, "---") || g_str_has_prefix(line, "![") || g_str_has_prefix(line, "[!")) return NULL;
    if (strchr("-*>+", *line) && line[1] == ' ') line += 2;
    gchar *number = line;
    while (g_ascii_isdigit(*number)) ++number;
    if (number != line && (*number == '.' || *number == ')') && number[1] == ' ') line = number + 2;
    g_autoptr(GString) plain = g_string_new(NULL);
    for (const gchar *p = line; *p;) {
        if (*p == '[') {
            const gchar *end = strchr(p + 1, ']');
            if (end && end[1] == '(') {
                const gchar *url_end = strchr(end + 2, ')');
                if (url_end) { g_string_append_len(plain, p + 1, end - p - 1); p = url_end + 1; continue; }
            }
        }
        if (*p == '<') {
            const gchar *end = strchr(p + 1, '>');
            if (end) { p = end + 1; continue; }
        }
        if (*p != '*' && *p != '`' && *p != '~') g_string_append_c(plain, *p);
        ++p;
    }
    return tidy(plain->str);
}

void tio_release_parse_metadata(TioRelease *release)
{
    release->level = TIO_RELEASE_OPTIONAL;
    release->notices = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    gboolean level_set = FALSE;
    const gchar *body = release->body ? release->body : "";
    g_autoptr(GString) visible = g_string_new(NULL);
    while (*body) {
        const gchar *open = strstr(body, "<!--");
        if (!open) { g_string_append(visible, body); break; }
        g_string_append_len(visible, body, open - body);
        const gchar *close = strstr(open + 4, "-->");
        if (!close) break; /* Incomplete comments never leak metadata into notices. */
        g_autofree gchar *payload = g_strndup(open + 4, close - open - 4);
        comment(release, payload, &level_set);
        g_string_append_c(visible, '\n'); body = close + 3;
    }
    g_auto(GStrv) lines = g_strsplit(visible->str, "\n", -1);
    gboolean fenced = FALSE;
    for (guint i = 0; lines[i]; ++i) {
        gchar *line = g_strstrip(lines[i]);
        if (g_str_has_prefix(line, "```") || g_str_has_prefix(line, "~~~")) { fenced = !fenced; continue; }
        if (fenced || release->summary) continue;
        gchar *candidate = summary_line(line);
        if (candidate && *candidate) release->summary = candidate; else g_free(candidate);
    }
    if (!level_set && release->name) {
        g_autofree gchar *lower = g_ascii_strdown(release->name, -1);
        if (strstr(lower, "[critical]") || strstr(lower, "[security]")) release->level = TIO_RELEASE_CRITICAL;
        else if (strstr(lower, "[recommended]")) release->level = TIO_RELEASE_RECOMMENDED;
    }
}
