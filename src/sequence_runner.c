/* SPDX-License-Identifier: GPL-3.0-only */
#include "sequence_expect.h"

/* All entry points and callbacks belong to one GLib main context. */
typedef struct {
    GByteArray *payload, *literal;
    guint *prefix, delay, timeout;
    gboolean proceed;
    pcre2_code *regex;
} RunnerStep;
struct _TioSequenceRunner {
    GPtrArray *steps;
    TioSequenceSend send;
    gpointer data;
    guint refs, timer, step, passes, repeat, matched;
    gboolean cancelled, paused, failed, awaiting, expecting, satisfied;
    gint64 due, remaining, accepted_us, deadline, timeout_remaining;
    GByteArray *rx;
    gboolean dirty;
};

static void runner_step_free(gpointer data)
{
    RunnerStep *step = data;
    g_byte_array_unref(step->payload);
    if (step->literal) g_byte_array_unref(step->literal);
    pcre2_code_free(step->regex);
    g_free(step->prefix); g_free(step);
}
static void runner_unref(gpointer data)
{
    TioSequenceRunner *runner = data;
    if (--runner->refs) return;
    g_ptr_array_unref(runner->steps);
    g_byte_array_unref(runner->rx);
    g_free(runner);
}
static void runner_fail(TioSequenceRunner *runner)
{
    runner->failed = TRUE;
    /* Source removal is performed by tick, so feed cannot invalidate its ID. */
}
static int regex_callout(pcre2_callout_block *block, void *data)
{
    (void)block;
    return g_get_monotonic_time() >= *(gint64 *)data ? PCRE2_ERROR_CALLOUT : 0;
}
static void check_regex(TioSequenceRunner *runner, RunnerStep *step)
{
    if (!step->regex || !runner->dirty || runner->satisfied) return;
    runner->dirty = FALSE;
    pcre2_match_context *context = pcre2_match_context_create(NULL);
    pcre2_set_match_limit(context, 10000);
    pcre2_set_depth_limit(context, 100);
    pcre2_set_heap_limit(context, 1024);
    gint64 until = g_get_monotonic_time() + 2000;
    pcre2_set_callout(context, regex_callout, &until);
    pcre2_match_data *match = pcre2_match_data_create_from_pattern(step->regex, NULL);
    int result = pcre2_match(step->regex, runner->rx->data, runner->rx->len, 0, 0, match, context);
    if (result >= 0) runner->satisfied = TRUE;
    else if (result != PCRE2_ERROR_NOMATCH) runner_fail(runner);
    pcre2_match_data_free(match);
    pcre2_match_context_free(context);
}
void tio_sequence_runner_feed_at(TioSequenceRunner *runner, const guint8 *bytes,
                                 gsize length, gint64 arrival_us)
{
    if (!runner || !runner->timer || runner->cancelled || runner->failed ||
        !runner->expecting || runner->satisfied || !bytes || !length) return;
    /* Pausing suspends deadlines, but RX remains eligible for this accepted step. */
    if (arrival_us < runner->accepted_us || (!runner->paused && arrival_us >= runner->deadline)) return;
    RunnerStep *step = g_ptr_array_index(runner->steps, runner->step - 1);
    if (step->regex) {
        gsize available = TIO_SEQUENCE_REGEX_BYTES - runner->rx->len;
        g_byte_array_append(runner->rx, bytes, (guint)MIN(available, length));
        runner->dirty = TRUE;
        if (length > available) {
            /* A long RX batch can contain the handshake before the limit. */
            check_regex(runner, step);
            if (!runner->satisfied) runner_fail(runner);
            g_byte_array_set_size(runner->rx, 0);
        }
    } else {
        /* KMP consumes binary data once with O(pattern length) retained memory. */
        for (gsize i = 0; i < length; ++i) {
            while (runner->matched && bytes[i] != step->literal->data[runner->matched])
                runner->matched = step->prefix[runner->matched - 1];
            if (bytes[i] == step->literal->data[runner->matched]) ++runner->matched;
            if (runner->matched == step->literal->len) { runner->satisfied = TRUE; break; }
        }
    }
}
void tio_sequence_runner_feed(TioSequenceRunner *runner, const guint8 *bytes, gsize length)
{
    tio_sequence_runner_feed_at(runner, bytes, length, g_get_monotonic_time());
}

static gboolean dispatch(TioSequenceRunner *runner)
{
    if (runner->cancelled) return G_SOURCE_REMOVE;
    if (runner->failed) goto failed;
    gint64 now = g_get_monotonic_time();
    if (runner->paused) return G_SOURCE_CONTINUE;
    if (runner->expecting) {
        RunnerStep *step = g_ptr_array_index(runner->steps, runner->step - 1);
        check_regex(runner, step);
        if (runner->failed) goto failed;
        if (!runner->satisfied && now < runner->deadline) return G_SOURCE_CONTINUE;
        if (!runner->satisfied && !step->proceed) goto failed;
        runner->expecting = FALSE;
    }
    if (now < runner->due) return G_SOURCE_CONTINUE;
    TioSequenceSendResult ready = runner->send(TIO_SEQUENCE_PROBE, NULL, runner->data);
    if (runner->cancelled) return G_SOURCE_REMOVE;
    if (runner->paused) return G_SOURCE_CONTINUE;
    if (ready == TIO_SEQUENCE_WAIT) return G_SOURCE_CONTINUE;
    if (ready != TIO_SEQUENCE_ACCEPT) goto failed;
    if (runner->awaiting) {
        runner->awaiting = FALSE;
        RunnerStep *step = g_ptr_array_index(runner->steps, runner->step - 1);
        runner->due = g_get_monotonic_time() + (gint64)MAX(step->delay, 10u) * 1000;
        return G_SOURCE_CONTINUE;
    }
    if (runner->step == runner->steps->len) {
        ++runner->passes;
        if (runner->repeat && runner->passes >= runner->repeat) {
            runner->timer = 0; return G_SOURCE_REMOVE;
        }
        runner->step = 0;
    }
    RunnerStep *step = g_ptr_array_index(runner->steps, runner->step);
    TioSequenceSendResult result = runner->send(TIO_SEQUENCE_WRITE, step->payload, runner->data);
    if (runner->cancelled) return G_SOURCE_REMOVE;
    if (result == TIO_SEQUENCE_WAIT) return G_SOURCE_CONTINUE;
    if (result != TIO_SEQUENCE_ACCEPT) goto failed;
    ++runner->step;
    runner->awaiting = TRUE;
    runner->expecting = step->literal || step->regex;
    runner->satisfied = FALSE; runner->matched = 0; runner->dirty = FALSE;
    g_byte_array_set_size(runner->rx, 0);
    runner->accepted_us = g_get_monotonic_time();
    runner->deadline = runner->accepted_us + (gint64)step->timeout * 1000;
    /* A callback may pause the runner synchronously during WRITE. */
    if (runner->paused) runner->timeout_remaining = (gint64)step->timeout * 1000;
    return G_SOURCE_CONTINUE;
failed:
    runner->failed = TRUE; runner->timer = 0;
    return G_SOURCE_REMOVE;
}
static gboolean tick(gpointer data)
{
    TioSequenceRunner *runner = data;
    ++runner->refs;
    gboolean keep = dispatch(runner);
    runner_unref(runner);
    return keep;
}
TioSequenceRunner *tio_sequence_runner_new(const TioSequence *sequence, gboolean loop,
                                         TioSequenceSend send, gpointer data, GError **error)
{
    if (!send) {
        g_set_error_literal(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE,
                            _("A send callback is required"));
        return NULL;
    }
    if (!tio_sequence_validate(sequence, error)) return NULL;
    TioSequenceRunner *runner = g_new0(TioSequenceRunner, 1);
    runner->refs = 1;
    runner->steps = g_ptr_array_new_with_free_func(runner_step_free);
    runner->rx = g_byte_array_new();
    runner->send = send; runner->data = data;
    runner->repeat = loop ? 0 : sequence->repeat_count;
    for (guint i = 0; i < sequence->steps->len; ++i) {
        TioSequenceStep *source = g_ptr_array_index(sequence->steps, i);
        RunnerStep *step = g_new0(RunnerStep, 1);
        step->payload = tio_payload_build(source->payload, source->mode != 0,
                                         source->ending, source->crc, NULL);
        step->delay = source->delay_ms; step->timeout = source->timeout_ms;
        step->proceed = source->timeout_continue;
        if (source->expect_mode == 1) {
            step->literal = tio_payload_build(source->expect, FALSE, 0, 0, NULL);
            step->prefix = g_new0(guint, step->literal->len);
            for (guint j = 1, k = 0; j < step->literal->len; ++j) {
                while (k && step->literal->data[j] != step->literal->data[k]) k = step->prefix[k - 1];
                if (step->literal->data[j] == step->literal->data[k]) ++k;
                step->prefix[j] = k;
            }
        } else if (source->expect_mode == 2) step->regex = tio_sequence_regex_compile(source->expect);
        g_ptr_array_add(runner->steps, step);
    }
    runner->timer = g_timeout_add(10, tick, runner);
    return runner;
}
void tio_sequence_runner_free(TioSequenceRunner *runner)
{
    if (!runner) return;
    runner->cancelled = TRUE;
    if (runner->timer) g_source_remove(runner->timer);
    runner->timer = 0; runner_unref(runner);
}
void tio_sequence_runner_pause(TioSequenceRunner *runner, gboolean paused)
{
    if (!runner || !runner->timer || runner->paused == paused) return;
    gint64 now = g_get_monotonic_time();
    if (paused) {
        runner->remaining = MAX(0, runner->due - now);
        runner->timeout_remaining = MAX(0, runner->deadline - now);
    } else {
        runner->due = now + runner->remaining;
        runner->deadline = now + runner->timeout_remaining;
    }
    runner->paused = paused;
}
gboolean tio_sequence_runner_active(const TioSequenceRunner *runner) { return runner && runner->timer; }
gboolean tio_sequence_runner_failed(const TioSequenceRunner *runner) { return runner && runner->failed; }
guint tio_sequence_runner_step(const TioSequenceRunner *runner) { return runner ? runner->step : 0; }
guint tio_sequence_runner_pass(const TioSequenceRunner *runner) { return runner ? runner->passes + 1 : 0; }
gboolean tio_sequence_runner_paused(const TioSequenceRunner *runner) { return runner && runner->paused; }
