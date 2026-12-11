/* SPDX-License-Identifier: GPL-3.0-only */
#include "sequence.h"
#include "sequence_ui_behavior.h"
#include <string.h>
typedef struct { GByteArray *bytes; guint writes; gboolean busy, fail; gint64 last; } Sink;
static TioSequenceSendResult send_step(TioSequenceOperation operation, const GByteArray *bytes, gpointer data)
{
    Sink *sink = data;
    if (sink->fail) return TIO_SEQUENCE_ERROR;
    if (sink->busy) return TIO_SEQUENCE_WAIT;
    if (operation == TIO_SEQUENCE_PROBE) { g_assert_null(bytes); return TIO_SEQUENCE_ACCEPT; }
    g_assert_nonnull(bytes);
    if (bytes->len) {
        g_byte_array_append(sink->bytes, bytes->data, bytes->len);
        sink->writes++;
        sink->last = g_get_monotonic_time();
    }
    return TIO_SEQUENCE_ACCEPT;
}
static void pump(guint ms)
{
    gint64 until = g_get_monotonic_time() + ms * 1000;
    while (g_get_monotonic_time() < until) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
}
/* GLib timeout sources can be dispatched late under CI load. Wait for the
 * observable transition, with a deadline, rather than treating a sleep as
 * proof that all write/probe/delay ticks have run. */
static void wait_for_writes(Sink *sink, guint count)
{
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (sink->writes < count && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_cmpuint(sink->writes, ==, count);
}
static void wait_finished(TioSequenceRunner *runner)
{
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (tio_sequence_runner_active(runner) && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_false(tio_sequence_runner_active(runner));
}
static void lifecycle(void)
{
    TioSequence *sequence = tio_sequence_new("Boot check");
    tio_sequence_add(sequence, "00 14 FF", 1, 0, 0, 80);
    tio_sequence_add(sequence, "AT", 0, 3, 0, 0);
    Sink sink = {.bytes = g_byte_array_new(), .busy = TRUE};
    TioSequenceRunner *runner = tio_sequence_runner_new(sequence, FALSE, send_step, &sink, NULL);
    g_assert_nonnull(runner);
    pump(40);
    g_assert_cmpuint(sink.writes, ==, 0);
    sink.busy = FALSE;
    wait_for_writes(&sink, 1);
    tio_sequence_runner_pause(runner, TRUE);
    pump(130);
    g_assert_cmpuint(sink.writes, ==, 1);
    tio_sequence_runner_pause(runner, FALSE);
    wait_finished(runner);
    g_assert_false(tio_sequence_runner_failed(runner));
    g_assert_cmpuint(sink.writes, ==, 2);
    const guint8 expected[] = {0, 0x14, 0xff, 'A', 'T', '\r', '\n'};
    g_assert_cmpmem(sink.bytes->data, sink.bytes->len, expected, sizeof expected);
    tio_sequence_runner_free(runner);
    sink.writes = 0;
    runner = tio_sequence_runner_new(sequence, TRUE, send_step, &sink, NULL);
    wait_for_writes(&sink, 3);
    tio_sequence_runner_free(runner);
    guint writes = sink.writes;
    pump(100);
    g_assert_cmpuint(sink.writes, ==, writes);
    sink.fail = TRUE;
    runner = tio_sequence_runner_new(sequence, FALSE, send_step, &sink, NULL);
    wait_finished(runner);
    g_assert_true(tio_sequence_runner_failed(runner));
    g_assert_cmpuint(sink.writes, ==, writes);
    tio_sequence_runner_free(runner);
    tio_sequence_free(sequence);
    g_byte_array_unref(sink.bytes);
}
static void serialization(void)
{
    TioSequence *sequence = tio_sequence_new("Reset and query");
    tio_sequence_add(sequence, "\\x03", 0, 0, 0, 100);
    tio_sequence_add(sequence, "01 03 00 00 00 0A", 1, 0, 2, 200);
    gsize length;
    g_autofree gchar *text = tio_sequence_encode(sequence, &length);
    TioSequence *restored = tio_sequence_decode(text, length, NULL);
    g_assert_nonnull(restored);
    g_assert_cmpstr(restored->name, ==, sequence->name);
    g_assert_cmpuint(restored->steps->len, ==, 2);
    TioSequenceStep *step = g_ptr_array_index(restored->steps, 1);
    g_assert_cmpuint(step->crc, ==, 2);
    g_assert_cmpuint(step->delay_ms, ==, 200);
    const char *invalid = "[sequence]\nversion=1\nname=X\ncount=1\n[step-1]\npayload=\\\\x\nmode=0\nending=0\ncrc=0\ndelay=0\n";
    g_assert_null(tio_sequence_decode(invalid, strlen(invalid), NULL));
    tio_sequence_free(sequence);
    tio_sequence_free(restored);
}

static void maximum_steps_roundtrip(void)
{
    TioSequence *sequence = tio_sequence_new("Maximum supported steps");
    for (guint i = 0; i < 256; ++i) tio_sequence_add(sequence, "AT", 0, 0, 0, 0);
    gsize length;
    g_autofree gchar *encoded = tio_sequence_encode(sequence, &length);
    g_assert_nonnull(encoded);
    TioSequence *decoded = tio_sequence_decode(encoded, length, NULL);
    g_assert_nonnull(decoded);
    g_assert_cmpuint(decoded->steps->len, ==, 256);
    tio_sequence_free(decoded);
    tio_sequence_free(sequence);
    g_autoptr(GString) lines = g_string_new("[sequence]\nversion=1\nname=X\ncount=1\n");
    for (guint i = 0; i < 2048; ++i) g_string_append(lines, "# ordinary comment\n");
    g_assert_null(tio_sequence_decode(lines->str, lines->len, NULL));
}

static void selection_snapshot(void)
{
    g_autoptr(GPtrArray) saved = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(saved, g_strdup("A"));
    g_ptr_array_add(saved, g_strdup("B"));
    g_autoptr(GPtrArray) snapshot = tio_sequence_snapshot(saved);
    g_ptr_array_remove_index(saved, 0);
    g_assert_cmpuint(tio_sequence_resolve(saved, g_ptr_array_index(snapshot, 0)), ==, G_MAXUINT);
    g_assert_cmpuint(tio_sequence_resolve(saved, g_ptr_array_index(snapshot, 1)), ==, 0);
    g_ptr_array_add(saved, g_strdup("B"));
    g_assert_cmpuint(tio_sequence_resolve(saved, "B"), ==, G_MAXUINT);
}

typedef struct { TioSequenceRunner *runner; guint calls; } ClosingSink;
static TioSequenceSendResult closing_send(TioSequenceOperation operation, const GByteArray *bytes, gpointer data)
{
    ClosingSink *sink = data;
    if (operation == TIO_SEQUENCE_PROBE) return TIO_SEQUENCE_ACCEPT;
    g_assert_nonnull(bytes);
    ++sink->calls;
    g_clear_pointer(&sink->runner, tio_sequence_runner_free);
    return TIO_SEQUENCE_ACCEPT;
}
static void callback_lifecycle(void)
{
    TioSequence *sequence = tio_sequence_new("Close after send");
    tio_sequence_add(sequence, "AT", 0, 0, 0, 0);
    ClosingSink sink = {0};
    sink.runner = tio_sequence_runner_new(sequence, FALSE, closing_send, &sink, NULL);
    pump(100);
    g_assert_null(sink.runner);
    g_assert_cmpuint(sink.calls, ==, 1);
    g_assert_null(tio_sequence_runner_new(sequence, FALSE, NULL, NULL, NULL));
    tio_sequence_free(sequence);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/sequence/lifecycle", lifecycle);
    g_test_add_func("/sequence/serialization", serialization);
    g_test_add_func("/sequence/maximum-steps", maximum_steps_roundtrip);
    g_test_add_func("/sequence/selection-snapshot", selection_snapshot);
    g_test_add_func("/sequence/callback-lifecycle", callback_lifecycle);
    return g_test_run();
}
