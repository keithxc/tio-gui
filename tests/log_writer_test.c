/* SPDX-License-Identifier: GPL-3.0-only */
#include "log_io.h"
#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>
#ifdef G_OS_WIN32
#include <io.h>
#define test_write _write
#else
#include <unistd.h>
#define test_write write
#endif

#define CHUNK 4096
#define QUEUE_BYTES (4 * 1024 * 1024)
typedef struct {
    GMutex lock;
    GCond ready;
    gboolean entered, released;
    gboolean interrupt_once;
    gsize write_limit;
    gsize fail_after;
    gsize written;
    gboolean done, success;
    GThread *producer;
    GError *error;
    gchar *dir, *path;
    TioLogWriter *log;
} Sink;

static gssize controlled_write(int fd, const guint8 *data, gsize length, gpointer context)
{
    Sink *sink = context;
    g_assert_true(sink->producer != g_thread_self());
    g_mutex_lock(&sink->lock);
    sink->entered = TRUE;
    g_cond_broadcast(&sink->ready);
    gint64 deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (!sink->released)
        g_assert_true(g_cond_wait_until(&sink->ready, &sink->lock, deadline));
    g_mutex_unlock(&sink->lock);

    if (sink->interrupt_once) {
        sink->interrupt_once = FALSE;
        errno = EINTR;
        return -1;
    }
    if (sink->written == sink->fail_after) {
        errno = ENOSPC;
        return -1;
    }
    length = MIN(length, sink->write_limit);
    length = MIN(length, sink->fail_after - sink->written);
    gssize count = test_write(fd, data, (guint)length);
    if (count > 0) sink->written += (gsize)count;
    return count;
}

static void closed(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    Sink *sink = data;
    g_assert_true(sink->producer == g_thread_self());
    g_assert_false(sink->done);
    sink->success = tio_log_finish(result, &sink->error);
    TioLogWriter *next = tio_log_open(sink->path, NULL);
    g_assert_nonnull(next);
    tio_log_unref(next);
    sink->done = TRUE;
}

static void start(Sink *sink)
{
    g_mutex_init(&sink->lock);
    g_cond_init(&sink->ready);
    sink->producer = g_thread_self();
    sink->dir = g_dir_make_tmp("writer-XXXXXX", NULL);
    g_assert_nonnull(sink->dir);
    sink->path = g_build_filename(sink->dir, "session.log", NULL);
    sink->log = tio_log_open(sink->path, NULL);
    g_assert_nonnull(sink->log);
    tio_log_test_set_write_func(sink->log, controlled_write, sink);
    tio_log_start(sink->log, FALSE, closed, sink);
}

static void await_inflight(Sink *sink)
{
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    g_mutex_lock(&sink->lock);
    while (!sink->entered)
        g_assert_true(g_cond_wait_until(&sink->ready, &sink->lock, deadline));
    g_mutex_unlock(&sink->lock);
}

static void release_sink(Sink *sink)
{
    g_mutex_lock(&sink->lock);
    sink->released = TRUE;
    g_cond_broadcast(&sink->ready);
    g_mutex_unlock(&sink->lock);
}

static void request_close(Sink *sink)
{
    tio_log_close(sink->log);
    tio_log_unref(sink->log);
    sink->log = NULL;
}

static void verify(Sink *sink, gint error_code, GBytes *expected)
{
    gint64 deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (!sink->done && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_true(sink->done);
    g_assert_cmpint(sink->success, ==, error_code < 0);
    if (error_code >= 0) g_assert_error(sink->error, G_IO_ERROR, error_code);
    g_clear_error(&sink->error);

    g_autofree gchar *contents = NULL;
    gsize size, expected_size;
    g_assert_true(g_file_get_contents(sink->path, &contents, &size, NULL));
    const guint8 *expected_data = g_bytes_get_data(expected, &expected_size);
    g_assert_cmpmem(contents, size, expected_data, expected_size);

    g_assert_cmpint(g_remove(sink->path), ==, 0);
    g_assert_cmpint(g_rmdir(sink->dir), ==, 0);
    g_free(sink->path);
    g_free(sink->dir);
    g_cond_clear(&sink->ready);
    g_mutex_clear(&sink->lock);
}

static void stalled(gboolean overflow)
{
    Sink sink = {.write_limit = G_MAXSIZE, .fail_after = G_MAXSIZE};
    start(&sink);
    g_autoptr(GBytes) chunk = g_bytes_new_take(g_malloc0(CHUNK), CHUNK);
    g_assert_true(tio_log_enqueue(sink.log, chunk));
    await_inflight(&sink);

    gint64 start_time = g_get_monotonic_time();
    for (guint i = 1; i < QUEUE_BYTES / CHUNK; ++i)
        g_assert_true(tio_log_enqueue(sink.log, chunk));
    gint64 producer_us = g_get_monotonic_time() - start_time;
    if (overflow) {
        g_autoptr(GBytes) extra = g_bytes_new_static("x", 1);
        g_assert_false(tio_log_enqueue(sink.log, extra));
        g_assert_false(tio_log_enqueue(sink.log, chunk));
        g_assert_cmpuint(tio_log_overflow_bytes(sink.log), ==, 1 + CHUNK);
    }
    g_assert_cmpint(tio_log_failed(sink.log), ==, overflow);
    request_close(&sink);
    g_main_context_iteration(NULL, FALSE);
    g_assert_false(sink.done);
    g_autoptr(GError) busy = NULL;
    g_assert_null(tio_log_open(sink.path, &busy));
    g_assert_error(busy, G_IO_ERROR, G_IO_ERROR_BUSY);
    release_sink(&sink);
    g_autoptr(GBytes) expected = g_bytes_new_take(g_malloc0(QUEUE_BYTES), QUEUE_BYTES);
    verify(&sink, overflow ? G_IO_ERROR_WOULD_BLOCK : -1, expected);
    g_test_message("Stalled sink: 1023 x 4096-byte enqueues in %" G_GINT64_FORMAT
                   " us, %u accepted bytes drained", producer_us, QUEUE_BYTES);
}
static void stalled_overflow(void) { stalled(TRUE); }
static void stalled_drain(void) { stalled(FALSE); }

static void failed_drain(gboolean overflow)
{
    Sink sink = {.write_limit = 3, .fail_after = 7};
    start(&sink);
    g_autoptr(GBytes) first = g_bytes_new_static("0123456789", 10);
    g_assert_true(tio_log_enqueue(sink.log, first));
    await_inflight(&sink);
    g_assert_true(tio_log_enqueue(sink.log, first));
    if (overflow) {
        g_autoptr(GBytes) oversized = g_bytes_new_take(g_malloc(QUEUE_BYTES), QUEUE_BYTES);
        g_assert_false(tio_log_enqueue(sink.log, oversized));
        g_assert_cmpuint(tio_log_overflow_bytes(sink.log), ==, QUEUE_BYTES);
    }
    release_sink(&sink);
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (!tio_log_failed(sink.log) && g_get_monotonic_time() < deadline)
        g_usleep(1000);
    g_assert_true(tio_log_failed(sink.log));
    g_assert_false(tio_log_enqueue(sink.log, first));
    g_assert_cmpuint(tio_log_overflow_bytes(sink.log), ==, overflow ? QUEUE_BYTES + 10 : 0);
    request_close(&sink);
    g_autoptr(GBytes) expected = g_bytes_new_from_bytes(first, 0, 7);
    verify(&sink, G_IO_ERROR_FAILED, expected);
}

static void write_error(void) { failed_drain(FALSE); }
static void overflow_and_write_error(void) { failed_drain(TRUE); }

static void short_writes(void)
{
    Sink sink = {.released = TRUE, .interrupt_once = TRUE, .write_limit = 3, .fail_after = G_MAXSIZE};
    start(&sink);
    g_autoptr(GBytes) payload = g_bytes_new_static("\0\1\2\3short writes\n", 17);
    g_assert_true(tio_log_enqueue(sink.log, payload));
    request_close(&sink);
    verify(&sink, -1, payload);
}

static void burst_order(void)
{
    Sink sink = {.released = TRUE, .write_limit = 8192, .fail_after = G_MAXSIZE};
    start(&sink);
    g_autoptr(GByteArray) sent = g_byte_array_new();
    for (guint32 sequence = 0; sequence < 32768; ++sequence) {
        guint32 little_endian = GUINT32_TO_LE(sequence);
        g_autoptr(GBytes) payload = g_bytes_new(&little_endian, sizeof little_endian);
        g_assert_true(tio_log_enqueue(sink.log, payload));
        g_byte_array_append(sent, (guint8 *)&little_endian, sizeof little_endian);
    }
    request_close(&sink);
    g_autoptr(GBytes) expected = g_byte_array_free_to_bytes(g_steal_pointer(&sent));
    verify(&sink, -1, expected);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/writer/stalled-overflow", stalled_overflow);
    g_test_add_func("/writer/stalled-drain", stalled_drain);
    g_test_add_func("/writer/write-error", write_error);
    g_test_add_func("/writer/overflow-write-error", overflow_and_write_error);
    g_test_add_func("/writer/short-writes", short_writes);
    g_test_add_func("/writer/burst-order", burst_order);
    return g_test_run();
}
