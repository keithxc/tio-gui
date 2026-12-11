/* SPDX-License-Identifier: GPL-3.0-only */
#include "console_search.h"
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>
#include <string.h>
#ifndef N_
#define N_(id) (id)
#endif

/* Text changes arrive before GTK mutates the buffer. No retained iterators,
 * snapshots or per-character text copies: only a dirty line and <=10000 spans. */
typedef struct {
    GtkTextBuffer *buffer; /* owner, deliberately not referenced */
    char *query, *detail;
    gboolean match_case, regex, local, ready;
    gint dirty, evicted;
    GArray *matches;
    pcre2_code *code;
    TioSearchStatus status, query_status;
} Search;

static void free_search(gpointer data)
{
    Search *s = data;
    pcre2_code_free(s->code);
    g_array_unref(s->matches);
    g_free(s->query); g_free(s->detail); g_free(s);
}

static gint line_start(const GtkTextIter *where)
{
    GtkTextIter start = *where;
    gtk_text_iter_set_line_offset(&start, 0);
    return gtk_text_iter_get_offset(&start);
}

static void inserted(GtkTextBuffer *buffer, GtkTextIter *where,
                     char *text, gint length, gpointer data)
{
    (void)buffer; (void)text; (void)length;
    Search *s = data;
    s->dirty = MIN(s->dirty, s->local ? line_start(where) : 0);
}

static void deleted(GtkTextBuffer *buffer, GtkTextIter *a,
                    GtkTextIter *b, gpointer data)
{
    (void)buffer;
    Search *s = data;
    gint end = gtk_text_iter_get_offset(b);
    /* Whole-line scrollback eviction cannot alter a line-local match in the
     * retained text, even with Unicode caseless matching. GTK shifts its tags. */
    if (s->local && s->ready && s->status == TIO_SEARCH_OK &&
        gtk_text_iter_get_offset(a) == 0 && gtk_text_iter_starts_line(b) &&
        s->dirty >= end) {
        /* The producer may evict a line per packet. Rebase the cached offsets
         * once at search refresh rather than walking every match per eviction. */
        s->evicted = (gint)MIN((gint64)s->evicted + end, G_MAXINT);
        if (s->dirty != G_MAXINT) s->dirty -= end;
        return;
    }
    s->dirty = MIN(s->dirty, s->local ? line_start(a) : 0);
}

static Search *get_search(GtkTextBuffer *buffer)
{
    Search *s = g_object_get_data(G_OBJECT(buffer), "tio-console-search");
    if (!s) {
        s = g_new0(Search, 1);
        s->buffer = buffer;
        s->matches = g_array_new(FALSE, FALSE, sizeof(TioSearchMatch));
        g_signal_connect(buffer, "insert-text", G_CALLBACK(inserted), s);
        g_signal_connect(buffer, "delete-range", G_CALLBACK(deleted), s);
        g_object_set_data_full(G_OBJECT(buffer), "tio-console-search", s, free_search);
    }
    return s;
}

static GtkTextTag *search_tag(GtkTextBuffer *buffer)
{
    GtkTextTagTable *table = gtk_text_buffer_get_tag_table(buffer);
    GtkTextTag *tag = gtk_text_tag_table_lookup(table, "tio-search-match");
    if (!tag) tag = gtk_text_buffer_create_tag(buffer, "tio-search-match",
        "background", "#e5b94b", "foreground", "#141414", NULL);
    gtk_text_tag_set_priority(tag, gtk_text_tag_table_get_size(table) - 1);
    return tag;
}

static void remove_tags(Search *s, GtkTextTag *tag, gint offset)
{
    GtkTextIter a, b;
    gtk_text_buffer_get_iter_at_offset(s->buffer, &a, offset);
    gtk_text_buffer_get_end_iter(s->buffer, &b);
    gtk_text_buffer_remove_tag(s->buffer, tag, &a, &b);
}

/* The test target can advance the clock at an exact PCRE callout. */
#ifdef TIO_SEARCH_TEST_CLOCK
gint64 tio_search_clock(void);
#else
#define tio_search_clock g_get_monotonic_time
#endif

static int deadline_callout(pcre2_callout_block *block, void *data)
{
    (void)block;
    return tio_search_clock() > *(gint64 *)data ? PCRE2_ERROR_CALLOUT : 0;
}

/* A fast-path expression must be unable to consume a line separator, inspect
 * text outside its match, or change PCRE options. Recognize a small grammar:
 * literal tokens, ASCII alphanumeric classes/ranges, digit/word escapes,
 * alternation and simple quantifiers. Everything else keeps full PCRE context. */
static gboolean line_local(const char *query, gboolean regex)
{
    for (const char *p = query; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if ((c < 32 && c != '\t') || c == 0x85 || c == 0x2028 || c == 0x2029)
            return FALSE;
        if (!regex || c >= 128) continue;
        if (c == '[') {
            ++p;
            const char *start = p;
            while (g_ascii_isalnum(*p) || *p == '_' || *p == '-') ++p;
            if (p == start || *p != ']') return FALSE;
        } else if (c == '\\') {
            ++p;
            if (*p != 'd' && *p != 'w') return FALSE;
        } else if (strchr(".^$(){}]", (int)c)) {
            return FALSE;
        }
    }
    return TRUE;
}

static void compile_query(Search *s, const char *query, gboolean match_case, gboolean regex)
{
    g_free(s->query);
    /* Retain at most one byte beyond the pattern cap to distinguish long input. */
    s->query = g_strndup(query, MIN(strlen(query), 4097));
    g_clear_pointer(&s->detail, g_free);
    pcre2_code_free(s->code); s->code = NULL;
    s->match_case = match_case; s->regex = regex;
    s->local = FALSE; s->ready = FALSE; s->dirty = 0;
    s->status = TIO_SEARCH_OK;
    if (!*query) { s->status = TIO_SEARCH_EMPTY; return; }
    if (strlen(query) > 4096) { s->status = TIO_SEARCH_PATTERN_LONG; return; }
    g_autofree char *pattern = regex ? g_strdup(query) : g_regex_escape_string(query, -1);
    int error; PCRE2_SIZE offset;
    s->code = pcre2_compile((PCRE2_SPTR)pattern, PCRE2_ZERO_TERMINATED,
        PCRE2_UTF | PCRE2_UCP | PCRE2_MULTILINE | PCRE2_AUTO_CALLOUT |
        PCRE2_NEVER_BACKSLASH_C | (match_case ? 0 : PCRE2_CASELESS), &error, &offset, NULL);
    if (!s->code) {
        PCRE2_UCHAR message[256]; pcre2_get_error_message(error, message, sizeof message);
        s->detail = g_strdup((const char *)message); s->status = TIO_SEARCH_INVALID;
    } else s->local = line_local(query, regex);
}

static gboolean scan(Search *s, const char *text, gint base)
{
    pcre2_match_data *match = pcre2_match_data_create_from_pattern(s->code, NULL);
    pcre2_match_context *context = pcre2_match_context_create(NULL);
    gint64 deadline = tio_search_clock() + 50000;
    pcre2_set_match_limit(context, 10000); pcre2_set_depth_limit(context, 100);
    pcre2_set_heap_limit(context, 1024); pcre2_set_callout(context, deadline_callout, &deadline);
    gsize length = strlen(text), cursor = 0, previous_byte = 0;
    gint previous_char = base;
    gboolean limited = FALSE;
    while (cursor <= length) {
        /* GtkTextBuffer supplies valid UTF-8 and cursor always lies on a character
         * boundary. Revalidating the remaining megabytes for each match is quadratic. */
        int rc = pcre2_match(s->code, (PCRE2_SPTR)text, length, cursor, PCRE2_NO_UTF_CHECK,
                             match, context);
        if (rc == PCRE2_ERROR_NOMATCH) break;
        if (rc < 0 || tio_search_clock() > deadline || s->matches->len >= 10000) {
            limited = TRUE; break;
        }
        PCRE2_SIZE *positions = pcre2_get_ovector_pointer(match);
        if (positions[1] > positions[0]) {
            gint start = previous_char + (gint)g_utf8_strlen(text + previous_byte,
                (gssize)(positions[0] - previous_byte));
            gint end = start + (gint)g_utf8_strlen(text + positions[0],
                (gssize)(positions[1] - positions[0]));
            TioSearchMatch item = {start, end}; g_array_append_val(s->matches, item);
            previous_byte = positions[1]; previous_char = end;
        }
        cursor = positions[1];
        /* Preserve the original console's empty-match advancement semantics. */
        if (positions[0] == positions[1]) {
            if (cursor == length) break;
            cursor = (gsize)(g_utf8_next_char(text + cursor) - text);
        }
    }
    pcre2_match_context_free(context); pcre2_match_data_free(match);
    return !limited;
}

const GArray *tio_console_search_matches(GtkTextBuffer *buffer, const char *query,
    gboolean match_case, gboolean regex, TioSearchStatus *status, const char **detail)
{
    Search *s = get_search(buffer);
    if (s->evicted) {
        guint kept = 0;
        for (guint i = 0; i < s->matches->len; ++i) {
            TioSearchMatch m = g_array_index(s->matches, TioSearchMatch, i);
            if (m.start < s->evicted) continue;
            m.start -= s->evicted; m.end -= s->evicted;
            g_array_index(s->matches, TioSearchMatch, kept++) = m;
        }
        g_array_set_size(s->matches, kept);
        s->evicted = 0;
    }
    if (!query) query = "";
    if (!s->query || strncmp(query, s->query, 4097) != 0 || match_case != s->match_case || regex != s->regex) {
        compile_query(s, query, match_case, regex);
        s->query_status = s->status;
    }
    /* Custom highlighter rules can add tags between two navigation calls. */
    GtkTextTag *tag = search_tag(buffer);
    if (!s->ready || s->dirty != G_MAXINT || s->status == TIO_SEARCH_LIMIT) {
        gint cut = s->ready && s->local && s->status == TIO_SEARCH_OK ? s->dirty : 0;
        if (cut == G_MAXINT) cut = 0;
        guint keep = 0;
        while (keep < s->matches->len &&
            g_array_index(s->matches, TioSearchMatch, keep).end <= cut) ++keep;
        g_array_set_size(s->matches, keep);
        remove_tags(s, tag, cut);
        s->status = s->query_status;
        if (*query && gtk_text_buffer_get_char_count(buffer) > 8 * 1024 * 1024)
            s->status = TIO_SEARCH_TEXT_LARGE;
        if (s->status == TIO_SEARCH_OK && s->code) {
            GtkTextIter a, b;
            gtk_text_buffer_get_iter_at_offset(buffer, &a, cut);
            gtk_text_buffer_get_end_iter(buffer, &b);
            g_autofree char *text = gtk_text_buffer_get_text(buffer, &a, &b, TRUE);
            if (!scan(s, text, cut)) s->status = TIO_SEARCH_LIMIT;
        }
        if (s->status != TIO_SEARCH_OK) {
            g_array_set_size(s->matches, 0);
            if (cut) remove_tags(s, tag, 0);
        } else {
            for (guint i = keep; i < s->matches->len; ++i) {
                TioSearchMatch m = g_array_index(s->matches, TioSearchMatch, i);
                GtkTextIter a, b;
                gtk_text_buffer_get_iter_at_offset(buffer, &a, m.start);
                gtk_text_buffer_get_iter_at_offset(buffer, &b, m.end);
                gtk_text_buffer_apply_tag(buffer, tag, &a, &b);
            }
        }
        s->dirty = G_MAXINT; s->ready = TRUE;
    }
    if (status) *status = s->status;
    if (detail) *detail = s->status == TIO_SEARCH_INVALID ? s->detail : NULL;
    return s->matches;
}

/* Messages are source IDs; presentation uses the caller's catalog mapping. */
static const char *status_message(TioSearchStatus status)
{
    switch (status) {
    case TIO_SEARCH_PATTERN_LONG: return N_("Search pattern is too long");
    case TIO_SEARCH_TEXT_LARGE: return N_("Search text is too large");
    case TIO_SEARCH_INVALID: return N_("Invalid search pattern");
    case TIO_SEARCH_LIMIT: return N_("Search limit reached; refine the pattern");
    default: return "";
    }
}

gboolean tio_console_search_present(GtkTextView *view, const char *query,
    gboolean match_case, gboolean regex, gboolean forward, TioSearchMode mode,
    GtkLabel *feedback, GtkWidget *entry, const char *(*translate)(const char *))
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    TioSearchStatus status; const char *detail;
    const GArray *matches = tio_console_search_matches(buffer, query, match_case, regex, &status, &detail);
    gtk_widget_remove_css_class(entry, "error");
    gtk_widget_set_tooltip_text(entry, status == TIO_SEARCH_INVALID ? detail : NULL);
    gtk_label_set_text(feedback, "");
    if (status == TIO_SEARCH_EMPTY) return FALSE;
    if (status != TIO_SEARCH_OK) {
        gtk_label_set_text(feedback, translate(status_message(status)));
        gtk_widget_add_css_class(entry, "error"); return FALSE;
    }
    if (!matches->len) { gtk_label_set_text(feedback, translate(N_("No matches"))); return FALSE; }
    GtkTextIter a, b;
    gboolean selected = gtk_text_buffer_get_selection_bounds(buffer, &a, &b);
    gint anchor = mode == TIO_SEARCH_FIRST || !selected ? (forward ? 0 : G_MAXINT)
        : gtk_text_iter_get_offset(forward ? &b : &a);
    gint index = forward ? 0 : (gint)matches->len - 1;
    if (forward) {
        for (guint i = 0; i < matches->len; ++i)
            if (g_array_index(matches, TioSearchMatch, i).start >= anchor) { index = (gint)i; break; }
    } else {
        for (gint i = (gint)matches->len - 1; i >= 0; --i)
            if (g_array_index(matches, TioSearchMatch, i).end <= anchor) { index = i; break; }
    }
    TioSearchMatch item = g_array_index(matches, TioSearchMatch, index);
    gtk_text_buffer_get_iter_at_offset(buffer, &a, item.start);
    gtk_text_buffer_get_iter_at_offset(buffer, &b, item.end);
    if (mode == TIO_SEARCH_REFRESH) {
        index = -1;
        if (gtk_text_buffer_get_selection_bounds(buffer, &a, &b)) {
            for (guint i = 0; i < matches->len; ++i) {
                TioSearchMatch m = g_array_index(matches, TioSearchMatch, i);
                if (m.start == gtk_text_iter_get_offset(&a) && m.end == gtk_text_iter_get_offset(&b)) {
                    index = (gint)i; break;
                }
            }
        }
    } else {
        gtk_text_buffer_select_range(buffer, &a, &b);
        gtk_text_view_scroll_to_iter(view, &a, 0.15, FALSE, 0, 0);
    }
    g_autofree char *count = g_strdup_printf("%d / %u", index + 1, matches->len);
    gtk_label_set_text(feedback, count);
    return TRUE;
}

void tio_console_font(GtkWidget *widget, guint points)
{
    GdkDisplay *display = gtk_widget_get_display(widget);
    GtkCssProvider *provider = g_object_get_data(G_OBJECT(display), "tio-font-provider");
    gtk_widget_add_css_class(widget, "tio-console-font");
    if (!provider) {
        provider = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(display,
            GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
        g_object_set_data_full(G_OBJECT(display), "tio-font-provider", provider, g_object_unref);
    }
    g_autofree gchar *css = g_strdup_printf(
        ".tio-console-font, .tio-console-font text { font-size: %upt; }", points);
    gtk_css_provider_load_from_string(provider, css);
}
