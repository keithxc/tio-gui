/* SPDX-License-Identifier: GPL-3.0-only */
#include "console_search.h"
#include "highlighter.h"
#include <string.h>

/* Keep match-count tests independent of host load and drive an exact timeout. */
static gint64 test_time;
static gboolean advance_clock;

gint64 tio_search_clock(void)
{
    gint64 now = test_time;
    if (advance_clock) test_time += G_TIME_SPAN_SECOND;
    return now;
}

static char *contents(GtkTextBuffer *buffer)
{
    GtkTextIter a, b;
    gtk_text_buffer_get_bounds(buffer, &a, &b);
    return gtk_text_buffer_get_text(buffer, &a, &b, TRUE);
}

static void append(GtkTextBuffer *buffer, const char *text)
{
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buffer, &end);
    gtk_text_buffer_insert(buffer, &end, text, -1);
}

static void erase(GtkTextBuffer *buffer, gint start, gint end)
{
    GtkTextIter a, b;
    gtk_text_buffer_get_iter_at_offset(buffer, &a, start);
    gtk_text_buffer_get_iter_at_offset(buffer, &b, end);
    gtk_text_buffer_delete(buffer, &a, &b);
}

/* Fresh buffers force the exact full-subject PCRE scan. Also compare every tag
 * character so an old/overextended highlight cannot hide behind correct spans. */
static guint equivalent(GtkTextBuffer *buffer, const char *query, gboolean cas, gboolean regex)
{
    g_autofree char *text = contents(buffer);
    g_autoptr(GtkTextBuffer) fresh = gtk_text_buffer_new(NULL);
    gtk_text_buffer_set_text(fresh, text, -1);
    TioSearchStatus actual_status, expected_status;
    const GArray *actual = tio_console_search_matches(buffer, query, cas, regex, &actual_status, NULL);
    const GArray *expected = tio_console_search_matches(fresh, query, cas, regex, &expected_status, NULL);
    g_assert_cmpint(actual_status, ==, expected_status);
    g_assert_cmpuint(actual->len, ==, expected->len);
    for (guint i = 0; i < actual->len; ++i) {
        TioSearchMatch a = g_array_index(actual, TioSearchMatch, i);
        TioSearchMatch e = g_array_index(expected, TioSearchMatch, i);
        g_assert_cmpint(a.start, ==, e.start); g_assert_cmpint(a.end, ==, e.end);
    }
    GtkTextTag *tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buffer), "tio-search-match");
    guint span = 0;
    for (gint i = 0; i <= gtk_text_buffer_get_char_count(buffer); ++i) {
        while (span < actual->len && g_array_index(actual, TioSearchMatch, span).end <= i) ++span;
        gboolean tagged = span < actual->len && g_array_index(actual, TioSearchMatch, span).start <= i;
        GtkTextIter iter; gtk_text_buffer_get_iter_at_offset(buffer, &iter, i);
        g_assert_cmpint(gtk_text_iter_has_tag(&iter, tag), ==, tagged);
    }
    return actual->len;
}

static void test_tail(void)
{
    g_autoptr(GtkTextBuffer) b = gtk_text_buffer_new(NULL);
    append(b, "false erRorX\nERROR okay\nER");
    g_assert_cmpuint(equivalent(b, "error", FALSE, FALSE), ==, 2);
    append(b, "ROR");
    g_assert_cmpuint(equivalent(b, "error", FALSE, FALSE), ==, 3);
    gint end = gtk_text_buffer_get_char_count(b);
    erase(b, end - 3, end); append(b, "ase");
    g_assert_cmpuint(equivalent(b, "error", FALSE, FALSE), ==, 2);
    append(b, "\nERROR ERROR\nerror"); equivalent(b, "error", FALSE, FALSE);
    erase(b, 0, 13); equivalent(b, "error", FALSE, FALSE);
    GtkTextIter at; gtk_text_buffer_get_iter_at_offset(b, &at, 3);
    gtk_text_buffer_insert(b, &at, "\nERROR\n", -1); equivalent(b, "error", FALSE, FALSE);
    erase(b, 2, 10); equivalent(b, "error", FALSE, FALSE);
    gtk_text_buffer_set_text(b, "", 0); equivalent(b, "error", FALSE, FALSE);
    append(b, "ERROR"); equivalent(b, "error", FALSE, FALSE);
    equivalent(b, "", FALSE, FALSE); equivalent(b, "error", FALSE, FALSE);
}

static void test_unicode(void)
{
    g_autoptr(GtkTextBuffer) b = gtk_text_buffer_new(NULL);
    append(b, "KkK ςσΣ éÉ 中文 😀\nK");
    g_assert_cmpuint(equivalent(b, "k", FALSE, FALSE), ==, 4);
    append(b, "KΣ"); equivalent(b, "k", FALSE, FALSE);
    erase(b, 0, 16); equivalent(b, "k", FALSE, FALSE);
    const char *queries[] = {"Σ", "é", "😀", "中文", "K", "k", "ss", "ß", "İ", "i"};
    for (guint i = 0; i < G_N_ELEMENTS(queries); ++i) {
        for (guint c = 0; c < 2; ++c) {
            equivalent(b, queries[i], (gboolean)c, FALSE);
            append(b, "\nKkK ςσΣ éÉ 中文 😀 ß ss İi\n");
            equivalent(b, queries[i], (gboolean)c, FALSE);
        }
    }
}

static void test_regex(void)
{
    const char *queries[] = {"error", "^error$", "(?<=head\\n)error", "head\\nerror",
        "(?s)head.*tail", "error(?=\\ntail)", "\\Aerror", "error\\z", "\\berror\\b",
        "(?i)error", "(?=error)|error", "^|error", "a*", "\\Kerror", "[", "\\C"};
    for (guint i = 0; i < G_N_ELEMENTS(queries); ++i) {
        g_autoptr(GtkTextBuffer) b = gtk_text_buffer_new(NULL);
        append(b, "head\nerror\ntail\nerrorX\ner");
        equivalent(b, queries[i], FALSE, TRUE);
        append(b, "ror\ntail"); equivalent(b, queries[i], FALSE, TRUE);
        erase(b, 0, 5); equivalent(b, queries[i], FALSE, TRUE);
        erase(b, 1, 4); equivalent(b, queries[i], FALSE, TRUE);
    }
    g_autoptr(GtkTextBuffer) b = gtk_text_buffer_new(NULL);
    append(b, "ab\ncd\nab\ncd");
    g_assert_cmpuint(equivalent(b, "ab\ncd", TRUE, FALSE), ==, 2);
    erase(b, 0, 3); equivalent(b, "ab\ncd", TRUE, FALSE);
    append(b, "\nab\ncd"); equivalent(b, "ab\ncd", TRUE, FALSE);
}

static void test_limits(void)
{
    g_autoptr(GtkTextBuffer) b = gtk_text_buffer_new(NULL);
    g_autoptr(GString) text = g_string_new(NULL);
    for (guint i = 0; i < 10000; ++i) g_string_append(text, "x\n");
    gtk_text_buffer_set_text(b, text->str, -1);
    g_assert_cmpuint(equivalent(b, "x", TRUE, FALSE), ==, 10000);
    append(b, "x\n");
    TioSearchStatus status;
    tio_console_search_matches(b, "x", TRUE, FALSE, &status, NULL);
    g_assert_cmpint(status, ==, TIO_SEARCH_LIMIT);
    equivalent(b, "x", TRUE, FALSE);
    erase(b, 0, 4);
    g_assert_cmpuint(equivalent(b, "x", TRUE, FALSE), ==, 9999);
    equivalent(b, "nomatch", TRUE, FALSE); equivalent(b, "x", TRUE, FALSE);
    char long_query[4098]; memset(long_query, 'x', sizeof long_query - 1); long_query[4097] = 0;
    equivalent(b, long_query, FALSE, FALSE); equivalent(b, "x", TRUE, FALSE);
    gtk_text_buffer_set_text(b, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!", -1);
    tio_console_search_matches(b, "^(a+)+$", TRUE, TRUE, &status, NULL);
    g_assert_cmpint(status, ==, TIO_SEARCH_LIMIT);
    gtk_text_buffer_set_text(b, "aa", -1);
    g_assert_cmpuint(equivalent(b, "^(a+)+$", TRUE, TRUE), ==, 1);
    equivalent(b, "(?=a)", TRUE, TRUE);
}

static void test_deadline_retry(void)
{
    g_autoptr(GtkTextBuffer) b = gtk_text_buffer_new(NULL);
    append(b, "Temperature=18\nTemperature=23");
    TioSearchStatus status;
    advance_clock = TRUE;
    tio_console_search_matches(b, "Temperature=[0-9]+", TRUE, TRUE, &status, NULL);
    g_assert_cmpint(status, ==, TIO_SEARCH_LIMIT);
    advance_clock = FALSE;
    g_assert_cmpuint(equivalent(b, "Temperature=[0-9]+", TRUE, TRUE), ==, 2);
}

static void test_line_patterns(void)
{
    const char *queries[] = {"溫度=[0-9]+", "WARN|ERROR", "[A-Z]+|[a-f]*", "\\w+",
        "aa*", "\\d+", "ab?", "[^x]+", "[[:space:]]+", "[A-溫]+", "a.+"};
    for (guint i = 0; i < G_N_ELEMENTS(queries); i++) {
        g_autoptr(GtkTextBuffer) b = gtk_text_buffer_new(NULL);
        append(b, "INFO aa溫度=17\nWARN error\nWARN 溫度=");
        equivalent(b, queries[i], FALSE, TRUE);
        append(b, "22\nERROR 溫度=30\na"); equivalent(b, queries[i], FALSE, TRUE);
        for (guint n = 0; n < 2; n++) {
            GtkTextIter line;
            gtk_text_buffer_get_iter_at_line(b, &line, 1);
            erase(b, 0, gtk_text_iter_get_offset(&line));
        }
        append(b, "b\n"); equivalent(b, queries[i], FALSE, TRUE);
    }
}

static void test_highlighter(void)
{
    g_autoptr(GtkTextBuffer) b = gtk_text_buffer_new(NULL);
    TioHighlighter *h = tio_highlighter_new(b);
    const char *chunks[] = {"head\nERROR\nER", "ROR", "\rready\033[K", "\nERROR\n",
        "ERROX\bR", "\r\033[2KREADY", "\n中文 😀 ERROR", "\rDONE\033[K\n"};
    for (guint i = 0; i < G_N_ELEMENTS(chunks); ++i) {
        tio_highlighter_feed(h, (const guint8 *)chunks[i], strlen(chunks[i]));
        tio_highlighter_flush(h);
        equivalent(b, "error", FALSE, FALSE);
    }
    /* Exercise highlighter's 64-line batched trim while a cached query exists. */
    for (guint i = 0; i < 10100; ++i) {
        const char *line = i % 100 == 0 ? "ERROR\n" : "okay\n";
        tio_highlighter_feed(h, (const guint8 *)line, strlen(line));
        if (i % 1000 == 0) { tio_highlighter_flush(h); equivalent(b, "error", FALSE, FALSE); }
    }
    tio_highlighter_flush(h); equivalent(b, "error", FALSE, FALSE);
    tio_highlighter_clear(h); equivalent(b, "error", FALSE, FALSE);
    tio_highlighter_feed(h, (const guint8 *)"ERROR", 5); tio_highlighter_flush(h);
    g_assert_cmpuint(equivalent(b, "error", FALSE, FALSE), ==, 1);
    tio_highlighter_free(h);
}

static void test_tabs_and_edits(void)
{
    /* Buffers may move between nested notebook panes; ownership stays with the
     * buffer, independent of views, tabs and the order of search operations. */
    GtkTextBuffer *tabs[3] = {gtk_text_buffer_new(NULL), gtk_text_buffer_new(NULL), gtk_text_buffer_new(NULL)};
    g_autoptr(GRand) rand = g_rand_new_with_seed(123456);
    const char *chunks[] = {"error", "\n", "ERROR", "x", "Σ", "😀", " ready\n", ".*"};
    const char *queries[] = {"error", "Σ", "😀", ".*", "x", "ready", "err", ""};
    for (guint i = 0; i < 500; ++i) {
        GtkTextBuffer *b = tabs[i % 3];
        gint count = gtk_text_buffer_get_char_count(b);
        if (i % 7 == 0 && count > 2) {
            gint start = g_rand_int_range(rand, 0, count - 1);
            erase(b, start, MIN(start + 3, count));
        } else append(b, chunks[g_rand_int_range(rand, 0, (gint)G_N_ELEMENTS(chunks))]);
        equivalent(b, queries[(i / 9) % G_N_ELEMENTS(queries)], i % 2 == 0, i % 3 == 0);
        equivalent(b, queries[(i / 9) % G_N_ELEMENTS(queries)], i % 2 == 0, i % 3 == 0);
    }
    for (guint i = 0; i < G_N_ELEMENTS(tabs); ++i) g_object_unref(tabs[i]);
}

static void test_navigation(void)
{
    if (!gtk_init_check()) { g_test_skip("Navigation requires a display"); return; }
    g_autoptr(GtkWidget) view = g_object_ref_sink(gtk_text_view_new());
    g_autoptr(GtkWidget) entry = g_object_ref_sink(gtk_entry_new());
    g_autoptr(GtkWidget) feedback = g_object_ref_sink(gtk_label_new(""));
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    append(b, "one ONE one");
    const TioSearchMode modes[] = {TIO_SEARCH_FIRST, TIO_SEARCH_NEXT, TIO_SEARCH_NEXT,
        TIO_SEARCH_NEXT, TIO_SEARCH_NEXT, TIO_SEARCH_REFRESH};
    const gboolean directions[] = {TRUE, TRUE, TRUE, TRUE, FALSE, TRUE};
    const gint offsets[] = {0, 4, 8, 0, 8, 8};
    for (guint i = 0; i < G_N_ELEMENTS(modes); ++i) {
        g_assert_true(tio_console_search(GTK_TEXT_VIEW(view), "one", FALSE, FALSE, directions[i],
            modes[i], GTK_LABEL(feedback), entry));
        GtkTextIter a, e; g_assert_true(gtk_text_buffer_get_selection_bounds(b, &a, &e));
        g_assert_cmpint(gtk_text_iter_get_offset(&a), ==, offsets[i]);
    }
    tio_console_search(GTK_TEXT_VIEW(view), "one", TRUE, FALSE, TRUE, TIO_SEARCH_FIRST, GTK_LABEL(feedback), entry);
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(feedback)), ==, "1 / 2");
    tio_console_search(GTK_TEXT_VIEW(view), "[", TRUE, TRUE, TRUE, TIO_SEARCH_FIRST, GTK_LABEL(feedback), entry);
    g_assert_true(gtk_widget_has_css_class(entry, "error"));
    tio_console_search(GTK_TEXT_VIEW(view), "", TRUE, FALSE, TRUE, TIO_SEARCH_FIRST, GTK_LABEL(feedback), entry);
    g_assert_false(gtk_widget_has_css_class(entry, "error"));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/search/tail", test_tail);
    g_test_add_func("/search/unicode", test_unicode);
    g_test_add_func("/search/regex", test_regex);
    g_test_add_func("/search/limits", test_limits);
    g_test_add_func("/search/deadline-retry", test_deadline_retry);
    g_test_add_func("/search/line-patterns", test_line_patterns);
    g_test_add_func("/search/highlighter", test_highlighter);
    g_test_add_func("/search/tabs-edits", test_tabs_and_edits);
    g_test_add_func("/search/navigation", test_navigation);
    return g_test_run();
}
