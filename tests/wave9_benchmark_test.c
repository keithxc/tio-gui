/* SPDX-License-Identifier: GPL-3.0-only */
#include "highlighter.h"
#include "console_search.h"
#include <string.h>

/* ASCII workload makes byte offsets an independent GTK-character oracle.
 * Each checkpoint validates every match, not only the aggregate count. */
static guint verify_search(GtkTextBuffer *buffer, const char *query, gint64 *elapsed)
{
    TioSearchStatus status;
    gint64 start = g_get_monotonic_time();
    const GArray *matches = tio_console_search_matches(buffer, query, TRUE, FALSE, &status, NULL);
    *elapsed += g_get_monotonic_time() - start;
    g_assert_cmpint(status, ==, TIO_SEARCH_OK); g_assert_nonnull(matches);
    GtkTextIter a, b; gtk_text_buffer_get_bounds(buffer, &a, &b);
    g_autofree char *text = gtk_text_buffer_get_text(buffer, &a, &b, FALSE);
    guint count = 0; gsize size = strlen(query);
    for (const char *p = text; (p = strstr(p, query)); p += size) {
        g_assert_cmpuint(count, <, matches->len);
        TioSearchMatch m = g_array_index(matches, TioSearchMatch, count++);
        g_assert_cmpint(m.start, ==, p - text); g_assert_cmpint(m.end, ==, p - text + size);
    }
    g_assert_cmpuint(count, ==, matches->len);
    return count;
}
static void benchmark(void)
{
    g_autoptr(GtkTextBuffer) buffer = gtk_text_buffer_new(NULL);
    TioHighlighter *h = tio_highlighter_new(buffer);
    gint64 feed_us = 0, search_us = 0, cached_us = 0;
    guint checkpoints = 0, peak_lines = 0, peak_chars = 0;
    for (guint base = 0; base < 100000; base += 100) {
        g_autoptr(GString) batch = g_string_new(NULL);
        for (guint i = base; i < base + 100; i++)
            g_string_append_printf(batch, "line=%06u %s\n", i, i % 97 == 0 ? "needle" : "normal");
        gint64 start = g_get_monotonic_time();
        /* Deliberately split the last line and search before completing it. */
        gsize cut = batch->len - 3;
        tio_highlighter_feed(h, (guint8 *)batch->str, cut); tio_highlighter_flush(h);
        feed_us += g_get_monotonic_time() - start;
        verify_search(buffer, "needle", &search_us);
        start = g_get_monotonic_time();
        tio_highlighter_feed(h, (guint8 *)batch->str + cut, 3); tio_highlighter_flush(h);
        feed_us += g_get_monotonic_time() - start;
        verify_search(buffer, "needle", &search_us);
        verify_search(buffer, "needle", &cached_us);
        guint lines = (guint)gtk_text_buffer_get_line_count(buffer);
        guint chars = (guint)gtk_text_buffer_get_char_count(buffer);
        peak_lines = MAX(peak_lines, lines); peak_chars = MAX(peak_chars, chars);
        g_assert_cmpuint(lines, <=, 10000); g_assert_cmpuint(chars, <=, 2 * 1024 * 1024);
        g_assert_cmpuint(lines, ==, MIN(base + 101, 10000u));
        checkpoints++;
    }
    /* Exact retained suffix: 9999 records plus GTK's empty final line. */
    GtkTextIter a, b; gtk_text_buffer_get_bounds(buffer, &a, &b);
    g_autofree char *actual = gtk_text_buffer_get_text(buffer, &a, &b, FALSE);
    g_autoptr(GString) expected = g_string_new(NULL);
    guint expected_matches = 0;
    for (guint i = 90001; i < 100000; i++) {
        g_string_append_printf(expected, "line=%06u %s\n", i, i % 97 == 0 ? "needle" : "normal");
        expected_matches += i % 97 == 0;
    }
    g_assert_cmpstr(actual, ==, expected->str);
    g_assert_cmpuint(verify_search(buffer, "needle", &search_us), ==, expected_matches);
    g_print("wave9 benchmark: input_lines=100000 checkpoints=%u retained_lines=%d peak_lines=%u peak_chars=%u matches=%u feed_ms=%.3f incremental_search_ms=%.3f cached_search_ms=%.3f\n",
        checkpoints, gtk_text_buffer_get_line_count(buffer), peak_lines, peak_chars, expected_matches,
        feed_us / 1000.0, search_us / 1000.0, cached_us / 1000.0);
    /* Exercise the separate character cap, even below the line-count cap. */
    tio_highlighter_clear(h);
    g_autofree char *wide = g_strnfill(8192, 'x');
    g_autofree char *line = g_strconcat(wide, "needle\n", NULL);
    for (guint i = 0; i < 300; i++) {
        tio_highlighter_feed(h, (guint8 *)line, strlen(line)); tio_highlighter_flush(h);
        g_assert_cmpint(gtk_text_buffer_get_line_count(buffer), <=, 10000);
        g_assert_cmpint(gtk_text_buffer_get_char_count(buffer), <=, 2 * 1024 * 1024);
    }
    g_assert_cmpint(gtk_text_buffer_get_char_count(buffer), >, 2 * 1024 * 1024 - 16384);
    g_assert_cmpuint(verify_search(buffer, "needle", &search_us), >, 0);
    tio_highlighter_clear(h);
    TioSearchStatus status;
    const GArray *empty = tio_console_search_matches(buffer, "needle", TRUE, FALSE, &status, NULL);
    g_assert_cmpuint(empty->len, ==, 0);
    tio_highlighter_free(h);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/wave9/benchmark/100k-bounded-incremental", benchmark);
    return g_test_run();
}
