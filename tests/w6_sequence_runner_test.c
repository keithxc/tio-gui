/* SPDX-License-Identifier: GPL-3.0-only */
/* Deterministic state-machine tests: compile with sequence.c and payload.c,
 * NOT sequence_runner.c (included below to replace only clock/source plumbing). */
#include <glib.h>
#include "sequence.h"
static gint64 clock_us;
static gint64 test_clock(void) { return clock_us; }
static guint test_add(guint ms, GSourceFunc callback, gpointer data)
{ (void)ms; (void)callback; (void)data; return 1; }
static gboolean test_remove(guint id) { g_assert_cmpuint(id, ==, 1); return TRUE; }
#define g_get_monotonic_time test_clock
#define g_timeout_add test_add
#define g_source_remove test_remove
#include "../src/sequence_runner.c"
#undef g_get_monotonic_time
#undef g_timeout_add
#undef g_source_remove

typedef struct {
    guint writes;
    gboolean busy, fail, pending, free_on_probe, free_on_write;
    TioSequenceRunner *runner;
} Sink;
static TioSequenceSendResult send_bytes(TioSequenceOperation op, const GByteArray *bytes, gpointer data)
{
    Sink *sink = data;
    if ((op == TIO_SEQUENCE_PROBE && sink->free_on_probe) ||
        (op == TIO_SEQUENCE_WRITE && sink->free_on_write)) {
        g_clear_pointer(&sink->runner, tio_sequence_runner_free);
        return TIO_SEQUENCE_ACCEPT;
    }
    if (sink->fail) return TIO_SEQUENCE_ERROR;
    if (sink->busy) return TIO_SEQUENCE_WAIT;
    if (op == TIO_SEQUENCE_WRITE) {
        g_assert_nonnull(bytes);
        if (sink->pending) return TIO_SEQUENCE_WAIT;
        ++sink->writes;
        /* RX delivered synchronously inside WRITE is still pre-acceptance. */
        tio_sequence_runner_feed(sink->runner, (const guint8 *)"OK", 2);
    }
    return TIO_SEQUENCE_ACCEPT;
}
static void advance(Sink *sink, guint ms)
{
    clock_us += (gint64)ms * 1000;
    if (tio_sequence_runner_active(sink->runner)) tick(sink->runner);
}
static TioSequence *make_sequence(guint expect_mode, const char *expect, gboolean proceed)
{
    TioSequence *seq = tio_sequence_new("test");
    tio_sequence_add(seq, "AT", 0, 0, 0, 0);
    TioSequenceStep *step = g_ptr_array_index(seq->steps, 0);
    step->expect = g_strdup(expect); step->expect_mode = expect_mode;
    step->timeout_ms = 100; step->timeout_continue = proceed;
    return seq;
}
static void start(Sink *sink, TioSequence *seq)
{
    clock_us = 1000000;
    sink->runner = tio_sequence_runner_new(seq, FALSE, send_bytes, sink, NULL);
    g_assert_nonnull(sink->runner);
}
static void finite_continuous(void)
{
    TioSequence *seq = make_sequence(0, NULL, FALSE);
    seq->repeat_count = 3;
    Sink sink = {0}; start(&sink, seq);
    for (guint i = 0; i < 20; ++i) advance(&sink, 10);
    g_assert_cmpuint(sink.writes, ==, 3);
    g_assert_false(tio_sequence_runner_active(sink.runner));
    g_assert_false(tio_sequence_runner_failed(sink.runner));
    tio_sequence_runner_free(sink.runner);
    seq->repeat_count = 0; sink = (Sink){0}; start(&sink, seq);
    for (guint i = 0; i < 20; ++i) advance(&sink, 10);
    g_assert_cmpuint(sink.writes, >, 3);
    g_assert_true(tio_sequence_runner_active(sink.runner));
    tio_sequence_runner_free(sink.runner); tio_sequence_free(seq);
}
static void binary_freshness(void)
{
    TioSequence *seq = make_sequence(1, "A\\x00\\xFFB", FALSE);
    tio_sequence_add(seq, "next", 0, 0, 0, 0);
    Sink sink = {.busy = TRUE}; start(&sink, seq);
    const guint8 response[] = {'A', 0, 255, 'B'};
    tio_sequence_runner_feed(sink.runner, response, sizeof response);
    advance(&sink, 10); g_assert_cmpuint(sink.writes, ==, 0);
    sink.busy = FALSE; sink.pending = TRUE;
    advance(&sink, 10); g_assert_cmpuint(sink.writes, ==, 0);
    tio_sequence_runner_feed(sink.runner, response, sizeof response);
    sink.pending = FALSE; advance(&sink, 10);
    tio_sequence_runner_feed_at(sink.runner, response, sizeof response, clock_us - 1);
    g_assert_false(sink.runner->satisfied);
    tio_sequence_runner_feed(sink.runner, response, 2);
    advance(&sink, 10); g_assert_cmpuint(sink.writes, ==, 1);
    tio_sequence_runner_feed(sink.runner, response + 2, 2);
    advance(&sink, 0); advance(&sink, 10);
    g_assert_cmpuint(sink.writes, ==, 2);
    tio_sequence_runner_free(sink.runner); tio_sequence_free(seq);
}
static void timeout_policies(void)
{
    for (guint proceed = 0; proceed <= 1; ++proceed) {
        TioSequence *seq = make_sequence(1, "OK", proceed != 0);
        Sink sink = {0}; start(&sink, seq); advance(&sink, 0);
        g_assert_false(sink.runner->satisfied); /* in-callback RX excluded */
        advance(&sink, 99); g_assert_true(tio_sequence_runner_active(sink.runner));
        /* At the deadline, newly delivered RX cannot rescue an expired wait. */
        clock_us += 1000;
        tio_sequence_runner_feed(sink.runner, (const guint8 *)"OK", 2);
        advance(&sink, 0); advance(&sink, 10);
        g_assert_false(tio_sequence_runner_active(sink.runner));
        g_assert_cmpint(tio_sequence_runner_failed(sink.runner), ==, !proceed);
        tio_sequence_runner_free(sink.runner); tio_sequence_free(seq);
    }
}
static void regex_binary_split(void)
{
    TioSequence *seq = make_sequence(2, "A\\x00[\\xFE-\\xFF]B", FALSE);
    Sink sink = {0}; start(&sink, seq); advance(&sink, 0);
    const guint8 response[] = {'A', 0, 255, 'B'};
    tio_sequence_runner_feed(sink.runner, response, 2); advance(&sink, 10);
    g_assert_true(sink.runner->expecting);
    tio_sequence_runner_feed(sink.runner, response + 2, 2); advance(&sink, 10);
    advance(&sink, 10);
    g_assert_false(tio_sequence_runner_active(sink.runner));
    g_assert_false(tio_sequence_runner_failed(sink.runner));
    tio_sequence_runner_free(sink.runner); tio_sequence_free(seq);
}
static void no_tail_reuse(void)
{
    TioSequence *seq = make_sequence(1, "OK", FALSE);
    tio_sequence_add(seq, "second", 0, 0, 0, 0);
    TioSequenceStep *step = g_ptr_array_index(seq->steps, 1);
    step->expect_mode = 1; step->expect = g_strdup("OK"); step->timeout_ms = 100;
    Sink sink = {0}; start(&sink, seq); advance(&sink, 0);
    tio_sequence_runner_feed(sink.runner, (const guint8 *)"OKOK", 4);
    advance(&sink, 0); advance(&sink, 10);
    g_assert_cmpuint(sink.writes, ==, 2);
    g_assert_false(sink.runner->satisfied);
    advance(&sink, 100);
    g_assert_true(tio_sequence_runner_failed(sink.runner));
    tio_sequence_runner_free(sink.runner); tio_sequence_free(seq);
}
static void pause_cancel(void)
{
    TioSequence *seq = make_sequence(1, "OK", FALSE);
    Sink sink = {0}; start(&sink, seq); advance(&sink, 0); advance(&sink, 50);
    tio_sequence_runner_pause(sink.runner, TRUE); advance(&sink, 10000);
    g_assert_true(tio_sequence_runner_active(sink.runner));
    tio_sequence_runner_pause(sink.runner, FALSE); advance(&sink, 49);
    g_assert_false(tio_sequence_runner_failed(sink.runner));
    /* Cancel in the middle of a wait; subsequent RX and ticks are harmless. */
    g_clear_pointer(&sink.runner, tio_sequence_runner_free);
    tio_sequence_runner_feed(sink.runner, (const guint8 *)"OK", 2); advance(&sink, 100);
    g_assert_cmpuint(sink.writes, ==, 1);
    sink = (Sink){0}; start(&sink, seq); advance(&sink, 0);
    tio_sequence_runner_pause(sink.runner, TRUE);
    tio_sequence_runner_feed(sink.runner, (const guint8 *)"OK", 2);
    advance(&sink, 10000); tio_sequence_runner_pause(sink.runner, FALSE);
    advance(&sink, 0); advance(&sink, 10);
    g_assert_false(tio_sequence_runner_failed(sink.runner));
    g_assert_false(tio_sequence_runner_active(sink.runner));
    tio_sequence_runner_free(sink.runner); tio_sequence_free(seq);
}
static void regex_limits(void)
{
    TioSequence *seq = make_sequence(2, "never", FALSE);
    Sink sink = {0}; start(&sink, seq); advance(&sink, 0);
    guint8 bytes[TIO_SEQUENCE_REGEX_BYTES + 1]; memset(bytes, 'a', sizeof bytes);
    tio_sequence_runner_feed(sink.runner, bytes, sizeof bytes); advance(&sink, 0);
    g_assert_true(tio_sequence_runner_failed(sink.runner));
    g_assert_cmpuint(sink.runner->rx->len, ==, 0);
    tio_sequence_runner_free(sink.runner); tio_sequence_free(seq);
    seq = make_sequence(2, "OK[0-9]", FALSE);
    sink = (Sink){0}; start(&sink, seq); advance(&sink, 0);
    memcpy(bytes + 40, "OK2", 3);
    tio_sequence_runner_feed(sink.runner, bytes, sizeof bytes);
    g_assert_true(sink.runner->satisfied);
    advance(&sink, 0); advance(&sink, 10);
    g_assert_false(tio_sequence_runner_failed(sink.runner));
    tio_sequence_runner_free(sink.runner); tio_sequence_free(seq);
    memset(bytes, 'a', sizeof bytes);
    seq = make_sequence(2, "(*NO_START_OPT)(a+)+$", FALSE);
    sink = (Sink){0}; start(&sink, seq); advance(&sink, 0);
    bytes[4095] = '!'; tio_sequence_runner_feed(sink.runner, bytes, 4096); advance(&sink, 0);
    g_assert_true(tio_sequence_runner_failed(sink.runner));
    tio_sequence_runner_free(sink.runner); tio_sequence_free(seq);
}
static void callback_cancel(void)
{
    TioSequence *seq = make_sequence(1, "OK", FALSE);
    for (guint probe = 0; probe <= 1; ++probe) {
        Sink sink = {.free_on_probe = probe != 0, .free_on_write = !probe};
        start(&sink, seq); advance(&sink, 0); g_assert_null(sink.runner);
    }
    tio_sequence_free(seq);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/w6/sequence/finite-continuous", finite_continuous);
    g_test_add_func("/w6/sequence/binary-freshness", binary_freshness);
    g_test_add_func("/w6/sequence/timeout", timeout_policies);
    g_test_add_func("/w6/sequence/regex-binary-split", regex_binary_split);
    g_test_add_func("/w6/sequence/no-tail-reuse", no_tail_reuse);
    g_test_add_func("/w6/sequence/pause-cancel", pause_cancel);
    g_test_add_func("/w6/sequence/regex-limits", regex_limits);
    g_test_add_func("/w6/sequence/callback-cancel", callback_cancel);
    return g_test_run();
}
