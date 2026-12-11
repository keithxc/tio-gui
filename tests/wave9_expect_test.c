/* SPDX-License-Identifier: GPL-3.0-only */
#include "sequence.h"
#include <string.h>
/* Production runner, only the timer registration and clock are deterministic.
 * No matcher, parsing, deadline, transition or RX logic is replaced. */
static gint64 now_us;
static gint64 fixed_clock(void) { return now_us; }
static guint fixed_add(guint ms, GSourceFunc fn, gpointer data)
{ (void)ms; (void)fn; (void)data; return 1; }
static gboolean fixed_remove(guint id) { g_assert_cmpuint(id, ==, 1); return TRUE; }
#define g_get_monotonic_time fixed_clock
#define g_timeout_add fixed_add
#define g_source_remove fixed_remove
#include "../src/sequence_runner.c"
#undef g_get_monotonic_time
#undef g_timeout_add
#undef g_source_remove

typedef struct { guint writes; gboolean busy; } Sink;
static TioSequenceSendResult send_bytes(TioSequenceOperation op, const GByteArray *b, gpointer data)
{
    Sink *sink = data;
    if (sink->busy) return TIO_SEQUENCE_WAIT;
    if (op == TIO_SEQUENCE_WRITE) {
        g_assert_cmpmem(b->data, b->len, "AT", 2); sink->writes++;
    } else g_assert_null(b);
    return TIO_SEQUENCE_ACCEPT;
}
static TioSequence *make(guint mode, const char *pattern)
{
    TioSequence *s = tio_sequence_new("Expect 串口");
    tio_sequence_add(s, "AT", 0, 0, 0, 0);
    TioSequenceStep *step = s->steps->pdata[0];
    step->expect = g_strdup(pattern); step->expect_mode = mode; step->timeout_ms = 100;
    return s;
}
static void pump(TioSequenceRunner *r, guint ms)
{
    now_us += (gint64)ms * 1000;
    if (tio_sequence_runner_active(r)) tick(r);
}
static void match_splits(void)
{
    const guint8 rx[] = {'z','A','B','A','B','A','B','A',0,255,'Z'};
    const char *patterns[] = {"ABABA\\x00\\xFFZ", "ABABA\\x00[\\xFE-\\xFF]Z"};
    for (guint mode = 1; mode <= 2; mode++) for (guint split = 0; split <= sizeof rx; split++) {
        TioSequence *s = make(mode, patterns[mode - 1]);
        gsize length; g_autofree char *ini = tio_sequence_encode(s, &length);
        TioSequence *parsed = tio_sequence_decode(ini, length, NULL);
        g_assert_nonnull(parsed);
        TioSequenceStep *p = parsed->steps->pdata[0];
        g_assert_cmpstr(p->expect, ==, patterns[mode - 1]);
        g_assert_cmpuint(p->timeout_ms, ==, 100); g_assert_cmpuint(p->expect_mode, ==, mode);
        Sink sink = {.busy = TRUE}; now_us = 1000000;
        TioSequenceRunner *r = tio_sequence_runner_new(parsed, FALSE, send_bytes, &sink, NULL);
        tio_sequence_runner_feed(r, rx, sizeof rx); pump(r, 0);
        g_assert_cmpuint(sink.writes, ==, 0);
        sink.busy = FALSE; pump(r, 0);
        tio_sequence_runner_feed_at(r, rx, sizeof rx, now_us - 1);
        g_assert_false(r->satisfied);
        tio_sequence_runner_feed(r, rx, split); pump(r, 0);
        if (split < sizeof rx) g_assert_true(tio_sequence_runner_active(r));
        tio_sequence_runner_feed(r, rx + split, sizeof rx - split); pump(r, 0);
        pump(r, 10); pump(r, 10);
        g_assert_false(tio_sequence_runner_active(r)); g_assert_false(tio_sequence_runner_failed(r));
        g_assert_cmpuint(sink.writes, ==, 1);
        tio_sequence_runner_free(r); tio_sequence_free(parsed); tio_sequence_free(s);
    }
}
static void deadline_and_freshness(void)
{
    for (guint mode = 1; mode <= 2; mode++) for (guint late = 0; late <= 1; late++) {
        TioSequence *s = make(mode, "OK"); Sink sink = {0}; now_us = 1000000;
        TioSequenceRunner *r = tio_sequence_runner_new(s, FALSE, send_bytes, &sink, NULL);
        pump(r, 0); now_us += late ? 100000 : 99999;
        tio_sequence_runner_feed(r, (const guint8 *)"OK", 2); pump(r, 0); pump(r, 10); pump(r, 10);
        g_assert_cmpint(tio_sequence_runner_failed(r), ==, late);
        g_assert_false(tio_sequence_runner_active(r));
        tio_sequence_runner_free(r); tio_sequence_free(s);
    }
    for (guint mode = 1; mode <= 2; mode++) {
        TioSequence *s = make(mode, "OK");
        tio_sequence_add(s, "AT", 0, 0, 0, 0);
        TioSequenceStep *step = s->steps->pdata[1];
        step->expect = g_strdup("OK"); step->expect_mode = mode; step->timeout_ms = 100;
        Sink sink = {0}; now_us = 1000000;
        TioSequenceRunner *r = tio_sequence_runner_new(s, FALSE, send_bytes, &sink, NULL);
        pump(r, 0); tio_sequence_runner_feed(r, (const guint8 *)"OKOK", 4);
        pump(r, 0); pump(r, 10); g_assert_cmpuint(sink.writes, ==, 2);
        pump(r, 100); g_assert_true(tio_sequence_runner_failed(r));
        tio_sequence_runner_free(r); tio_sequence_free(s);
    }
}
static void regex_window(void)
{
    for (guint excess = 0; excess < 2; excess++) {
        TioSequence *s = make(2, "END\\z"); Sink sink = {0}; now_us = 1000000;
        TioSequenceRunner *r = tio_sequence_runner_new(s, FALSE, send_bytes, &sink, NULL);
        pump(r, 0);
        guint8 bytes[8193]; memset(bytes, 'a', sizeof bytes);
        if (!excess) memcpy(bytes + 8189, "END", 3);
        for (guint at = 0; at < 8192 + excess;) {
            guint n = MIN(37u, 8192 + excess - at);
            tio_sequence_runner_feed(r, bytes + at, n); pump(r, 0); at += n;
            g_assert_cmpuint(r->rx->len, <=, 8192);
        }
        pump(r, 10); pump(r, 10);
        g_assert_cmpint(tio_sequence_runner_failed(r), ==, excess);
        g_assert_false(tio_sequence_runner_active(r));
        tio_sequence_runner_free(r); tio_sequence_free(s);
    }
}
static void repeated_transitions(void)
{
    TioSequence *s = make(1, "OK"); s->repeat_count = 1000;
    Sink sink = {0}; now_us = 1000000;
    TioSequenceRunner *r = tio_sequence_runner_new(s, FALSE, send_bytes, &sink, NULL);
    pump(r, 0);
    for (guint pass = 0; pass < 1000; pass++) {
        g_assert_cmpuint(sink.writes, ==, pass + 1);
        tio_sequence_runner_feed(r, (const guint8 *)"O", 1);
        g_assert_false(r->satisfied);
        tio_sequence_runner_pause(r, TRUE); pump(r, 1000);
        g_assert_true(tio_sequence_runner_active(r));
        tio_sequence_runner_feed(r, (const guint8 *)"K", 1);
        tio_sequence_runner_pause(r, FALSE); pump(r, 0); pump(r, 10);
        g_assert_cmpuint(r->rx->len, ==, 0);
    }
    g_assert_cmpuint(sink.writes, ==, 1000);
    g_assert_false(tio_sequence_runner_active(r)); g_assert_false(tio_sequence_runner_failed(r));
    tio_sequence_runner_free(r); tio_sequence_free(s);
}

static void config_boundaries(void)
{
    const char *invalid[] = {"[", "(*UTF)OK", "(*UCP)OK"};
    for (guint i = 0; i < G_N_ELEMENTS(invalid); i++) {
        TioSequence *s = make(2, invalid[i]); g_assert_false(tio_sequence_validate(s, NULL)); tio_sequence_free(s);
    }
    for (guint mode = 1; mode <= 2; mode++) {
        TioSequence *s = make(mode, "OK"); TioSequenceStep *p = s->steps->pdata[0];
        const guint timeouts[] = {0,1,60000,60001};
        for (guint i = 0; i < G_N_ELEMENTS(timeouts); i++) {
            p->timeout_ms = timeouts[i];
            g_assert_cmpint(tio_sequence_validate(s, NULL), ==, i == 1 || i == 2);
        }
        p->timeout_ms = 100;
        g_free(p->expect); p->expect = g_strnfill(1024, 'a');
        g_assert_true(tio_sequence_validate(s, NULL));
        g_free(p->expect); p->expect = g_strnfill(1025, 'a');
        g_assert_false(tio_sequence_validate(s, NULL)); tio_sequence_free(s);
    }
    TioSequence *s = make(1, "OK");
    gsize n; g_autofree char *ini = tio_sequence_encode(s, &n);
    for (gsize len = 0; len < n; len++) {
        /* Some complete prefixes are valid INI with optional trailing fields;
         * any accepted prefix must revalidate and re-encode successfully. */
        TioSequence *p = tio_sequence_decode(ini, len, NULL);
        if (p) { g_assert_true(tio_sequence_validate(p, NULL)); tio_sequence_free(p); }
    }
    g_autoptr(GKeyFile) file = g_key_file_new();
    g_assert_true(g_key_file_load_from_data(file, ini, n, 0, NULL));
    const char *keys[] = {"expect-mode", "timeout", "timeout-continue", "mode", "ending", "crc", "delay"};
    for (guint i = 0; i < G_N_ELEMENTS(keys); i++) {
        g_key_file_set_integer(file, "step-1", keys[i], -1);
        g_autofree char *bad = g_key_file_to_data(file, &n, NULL);
        g_assert_null(tio_sequence_decode(bad, n, NULL));
        g_assert_true(g_key_file_load_from_data(file, ini, strlen(ini), 0, NULL));
    }
    tio_sequence_free(s);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/wave9/expect/config", config_boundaries);
    g_test_add_func("/wave9/expect/1000-repeat-pause", repeated_transitions);
    g_test_add_func("/wave9/expect/splits", match_splits);
    g_test_add_func("/wave9/expect/deadline-freshness", deadline_and_freshness);
    g_test_add_func("/wave9/expect/regex-window", regex_window);
    return g_test_run();
}
