/* SPDX-License-Identifier: GPL-3.0-only */
#include "log_io.h"
#include <glib/gstdio.h>
#include <errno.h>
#include <string.h>
#ifdef G_OS_WIN32
#include <io.h>
#define test_write _write
#define test_close _close
#else
#include <unistd.h>
#define test_write write
#define test_close close
#endif
#define MIB (1024U * 1024U)
typedef struct { gchar *directory, *path; } Fixture;
static void setup(Fixture *fixture, gconstpointer data)
{
    (void)data;
    fixture->directory = g_dir_make_tmp("w15-rotation-XXXXXX", NULL);
    g_assert_nonnull(fixture->directory);
    fixture->path = g_build_filename(fixture->directory, "serial.log", NULL);
}
static void teardown(Fixture *fixture, gconstpointer data)
{
    (void)data;
    GDir *directory = g_dir_open(fixture->directory, 0, NULL); const char *name;
    while ((name = g_dir_read_name(directory))) {
        g_autofree gchar *path = g_build_filename(fixture->directory, name, NULL);
        g_assert_cmpint(g_remove(path), ==, 0);
    }
    g_dir_close(directory);
    g_assert_cmpint(g_rmdir(fixture->directory), ==, 0);
    g_free(fixture->path); g_free(fixture->directory);
}
static gint by_name(gconstpointer a, gconstpointer b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static GPtrArray *parts(Fixture *fixture)
{
    GPtrArray *result = g_ptr_array_new_with_free_func(g_free);
    GDir *directory = g_dir_open(fixture->directory, 0, NULL); const char *name;
    while ((name = g_dir_read_name(directory))) {
        if (strstr(name, "-part") && g_str_has_suffix(name, ".log"))
            g_ptr_array_add(result, g_build_filename(fixture->directory, name, NULL));
    }
    g_dir_close(directory); g_ptr_array_sort(result, by_name); return result;
}
static gboolean put(TioLogRotation *rotation, const guint8 *bytes, gsize length, GError **error)
{
    while (length) {
        int fd; gsize available;
        if (!tio_log_rotation_prepare(rotation, length, &fd, &available, error)) return FALSE;
        g_assert_cmpuint(available, >, 0);
        gssize count = test_write(fd, bytes, (guint)available);
        if (count < 0 && errno == EINTR) continue;
        g_assert_cmpint(count, >, 0);
        bytes += count; length -= (gsize)count;
        if (!tio_log_rotation_written(rotation, (gsize)count, error)) return FALSE;
    }
    return TRUE;
}
static void verify_join(Fixture *fixture, const guint8 *expected, gsize length, guint count)
{
    g_autoptr(GPtrArray) files = parts(fixture);
    g_assert_cmpuint(files->len, ==, count);
    g_autoptr(GByteArray) joined = g_byte_array_new();
    for (guint i = 0; i < files->len; i++) {
        g_autofree gchar *content = NULL; gsize size;
        g_assert_true(g_file_get_contents(g_ptr_array_index(files, i), &content, &size, NULL));
        g_assert_cmpuint(size, >, 0); g_assert_cmpuint(size, <=, MIB);
        g_assert_true(g_regex_match_simple("[0-9]{8}-[0-9]{6}-part[0-9]{3,}\\.log$", g_ptr_array_index(files, i), 0, 0));
        g_byte_array_append(joined, (guint8 *)content, (guint)size);
    }
    g_assert_cmpmem(joined->data, joined->len, expected, length);
}
static void exact_bytes(Fixture *fixture, gconstpointer data)
{
    (void)data;
    g_assert_true(g_file_set_contents(fixture->path, "unrelated", -1, NULL));
    TioLogRotationPolicy policy = {MIB, 0, 0};
    TioLogRotation *rotation = tio_log_rotation_new(fixture->path, &policy, NULL);
    g_assert_nonnull(rotation);
    gsize length = 2 * MIB + 37; g_autofree guint8 *payload = g_malloc(length);
    for (gsize i = 0; i < length; i++) payload[i] = (guint8)(i * 131 + i / 17);
    /* One giant receive chunk must split without losing, duplicating or
     * inserting a byte, including embedded NULs. */
    g_assert_true(put(rotation, payload, length, NULL));
    g_assert_true(tio_log_rotation_close(rotation, NULL)); tio_log_rotation_free(rotation);
    verify_join(fixture, payload, length, 3);
    g_autofree gchar *chosen = NULL; g_assert_true(g_file_get_contents(fixture->path, &chosen, NULL, NULL));
    g_assert_cmpstr(chosen, ==, "unrelated");
}
static void exact_boundary(Fixture *fixture, gconstpointer data)
{
    (void)data; TioLogRotationPolicy policy = {MIB, 0, 0};
    TioLogRotation *rotation = tio_log_rotation_new(fixture->path, &policy, NULL);
    g_autofree guint8 *payload = g_malloc0(MIB);
    g_assert_true(put(rotation, payload, MIB, NULL));
    tio_log_rotation_free(rotation); verify_join(fixture, payload, MIB, 1);
}
static void elapsed(Fixture *fixture, gconstpointer data)
{
    guint interval = GPOINTER_TO_UINT(data); TioLogRotationPolicy policy = {0, interval, 0};
    TioLogRotation *rotation = tio_log_rotation_new(fixture->path, &policy, NULL);
    tio_log_rotation_test_clock(rotation, 100);
    g_assert_true(put(rotation, (guint8 *)"A", 1, NULL));
    tio_log_rotation_test_clock(rotation, 100 + (gint64)interval * G_TIME_SPAN_SECOND - 1);
    g_assert_true(put(rotation, (guint8 *)"B", 1, NULL));
    tio_log_rotation_test_clock(rotation, 100 + (gint64)interval * G_TIME_SPAN_SECOND);
    int fd; gsize available;
    g_assert_true(tio_log_rotation_prepare(rotation, 0, &fd, &available, NULL));
    g_autoptr(GPtrArray) before = parts(fixture); g_assert_cmpuint(before->len, ==, 1);
    g_assert_true(put(rotation, (guint8 *)"C", 1, NULL));
    tio_log_rotation_free(rotation); verify_join(fixture, (guint8 *)"ABC", 3, 2);
}
static void retained(Fixture *fixture, gconstpointer data)
{
    (void)data; TioLogRotationPolicy policy = {MIB, 0, 2};
    TioLogRotation *rotation = tio_log_rotation_new(fixture->path, &policy, NULL);
    g_assert_nonnull(rotation);
    g_autofree guint8 *payload = g_malloc0(MIB); g_assert_true(put(rotation, payload, MIB, NULL));
    memset(payload, 1, MIB); g_assert_true(put(rotation, payload, MIB, NULL));
    g_assert_true(put(rotation, (guint8 *)"tail", 4, NULL));
    tio_log_rotation_free(rotation);
    g_autoptr(GPtrArray) files = parts(fixture); g_assert_cmpuint(files->len, ==, 2);
    g_assert_nonnull(strstr(g_ptr_array_index(files, 0), "-part002.log"));
    g_assert_nonnull(strstr(g_ptr_array_index(files, 1), "-part003.log"));
}
static void simultaneous(Fixture *fixture, gconstpointer data)
{
    (void)data; TioLogRotationPolicy policy = {MIB, 0, 1};
    TioLogRotation *a = tio_log_rotation_new(fixture->path, &policy, NULL);
    TioLogRotation *b = tio_log_rotation_new(fixture->path, &policy, NULL);
    g_assert_nonnull(a); g_assert_nonnull(b);
    g_assert_true(put(a, (guint8 *)"A", 1, NULL)); g_assert_true(put(b, (guint8 *)"B", 1, NULL));
    tio_log_rotation_free(a); tio_log_rotation_free(b);
    g_autoptr(GPtrArray) files = parts(fixture); g_assert_cmpuint(files->len, ==, 2);
}
static void collision(Fixture *fixture, gconstpointer data)
{
    (void)data; TioLogRotationPolicy policy = {MIB, 0, 0};
    TioLogRotation *rotation = tio_log_rotation_new(fixture->path, &policy, NULL);
    g_autofree guint8 *payload = g_malloc0(MIB); g_assert_true(put(rotation, payload, MIB, NULL));
    g_assert_true(g_file_set_contents(fixture->path, "existing", -1, NULL));
    tio_log_rotation_test_next_name(rotation, "serial.log");
    g_autoptr(GError) error = NULL;
    g_assert_false(put(rotation, (guint8 *)"x", 1, &error)); g_assert_nonnull(error);
    tio_log_rotation_free(rotation);
    g_autofree gchar *content = NULL; g_assert_true(g_file_get_contents(fixture->path, &content, NULL, NULL));
    g_assert_cmpstr(content, ==, "existing");
}
#ifndef G_OS_WIN32
static void replaced_part(Fixture *fixture, gconstpointer data)
{
    (void)data; TioLogRotationPolicy policy = {MIB, 0, 1};
    TioLogRotation *rotation = tio_log_rotation_new(fixture->path, &policy, NULL);
    g_autofree guint8 *payload = g_malloc0(MIB); g_assert_true(put(rotation, payload, MIB, NULL));
    g_autoptr(GPtrArray) files = parts(fixture); const char *old = g_ptr_array_index(files, 0);
    g_autofree gchar *moved = g_build_filename(fixture->directory, "moved.log", NULL);
    g_assert_cmpint(g_rename(old, moved), ==, 0); g_assert_true(g_file_set_contents(old, "replacement", -1, NULL));
    g_autoptr(GError) error = NULL; g_assert_false(put(rotation, (guint8 *)"x", 1, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_FAILED); tio_log_rotation_free(rotation);
    g_autofree gchar *content = NULL; g_assert_true(g_file_get_contents(old, &content, NULL, NULL));
    g_assert_cmpstr(content, ==, "replacement"); g_assert_true(g_file_test(moved, G_FILE_TEST_IS_REGULAR));
}
#endif
typedef struct { gboolean done, ok; GError *error; } Completion;
static void completed(GObject *object, GAsyncResult *result, gpointer data)
{
    (void)object; Completion *completion = data;
    completion->ok = tio_log_finish(result, &completion->error); completion->done = TRUE;
}
static void await(Completion *completion)
{
    gint64 deadline = g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND;
    while (!completion->done && g_get_monotonic_time() < deadline) { g_main_context_iteration(NULL, FALSE); g_usleep(1000); }
    g_assert_true(completion->done); g_assert_no_error(completion->error); g_assert_true(completion->ok);
}
static void writer_bytes(Fixture *fixture, gconstpointer data)
{
    (void)data; TioLogRotationPolicy policy = {MIB, 0, 0};
    TioLogWriter *writer = tio_log_open_rotating(fixture->path, &policy, NULL); g_assert_nonnull(writer);
    Completion completion = {0}; tio_log_start(writer, FALSE, completed, &completion);
    gsize length = 2 * MIB + 19; g_autofree guint8 *payload = g_malloc(length);
    for (gsize i = 0; i < length; i++) payload[i] = (guint8)(i * 97);
    g_autoptr(GBytes) bytes = g_bytes_new(payload, length); g_assert_true(tio_log_enqueue(writer, bytes));
    tio_log_close(writer); tio_log_unref(writer); await(&completion); verify_join(fixture, payload, length, 3);
}
typedef struct { gsize written; } FailedSink;
static gssize short_then_fail(int fd, const guint8 *bytes, gsize length, gpointer data)
{
    FailedSink *sink = data;
    if (sink->written == MIB + 7) { errno = ENOSPC; return -1; }
    length = MIN(length, (gsize)(MIB + 7) - sink->written);
    length = MIN(length, (gsize)8191);
    gssize count = test_write(fd, bytes, (guint)length);
    if (count > 0) sink->written += (gsize)count;
    return count;
}
static void writer_error(Fixture *fixture, gconstpointer data)
{
    (void)data; TioLogRotationPolicy policy = {MIB, 0, 1};
    TioLogWriter *writer = tio_log_open_rotating(fixture->path, &policy, NULL);
    g_assert_nonnull(writer); FailedSink sink = {0};
    tio_log_test_set_write_func(writer, short_then_fail, &sink);
    Completion completion = {0}; tio_log_start(writer, FALSE, completed, &completion);
    g_autoptr(GBytes) bytes = g_bytes_new_take(g_malloc0(2 * MIB), 2 * MIB);
    g_assert_true(tio_log_enqueue(writer, bytes)); tio_log_close(writer); tio_log_unref(writer);
    gint64 deadline = g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND;
    while (!completion.done && g_get_monotonic_time() < deadline) { g_main_context_iteration(NULL, FALSE); g_usleep(1000); }
    g_assert_true(completion.done); g_assert_false(completion.ok);
    g_assert_error(completion.error, G_IO_ERROR, G_IO_ERROR_FAILED); g_clear_error(&completion.error);
    g_assert_cmpuint(sink.written, ==, MIB + 7);
    /* The replacement part was written before retention expired the old
     * one. A later disk failure preserves that accepted partial part. */
    g_autoptr(GPtrArray) files = parts(fixture); g_assert_cmpuint(files->len, ==, 1);
    g_autofree gchar *content = NULL; gsize size;
    g_assert_true(g_file_get_contents(g_ptr_array_index(files, 0), &content, &size, NULL));
    g_assert_cmpuint(size, ==, 7);
}
#ifndef G_OS_WIN32
static void child_pipe_error(Fixture *fixture, gconstpointer data)
{
    (void)data; TioLogRotationPolicy policy = {MIB, 0, 0};
    TioLogWriter *writer = tio_log_open_rotating(fixture->path, &policy, NULL); g_assert_nonnull(writer);
    tio_log_test_fail_pipe_read(writer); Completion completion = {0};
    int fd = tio_log_dup_fd_async(writer, completed, &completion, NULL); g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(close(fd), ==, 0);
    gint64 deadline = g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND;
    while (!completion.done && g_get_monotonic_time() < deadline) { g_main_context_iteration(NULL, FALSE); g_usleep(1000); }
    g_assert_true(completion.done); g_assert_false(completion.ok); g_assert_true(tio_log_failed(writer));
    g_assert_error(completion.error, G_IO_ERROR, G_IO_ERROR_FAILED);
    g_clear_error(&completion.error); tio_log_unref(writer);
}
static void child_pipe(Fixture *fixture, gconstpointer data)
{
    (void)data; TioLogRotationPolicy policy = {MIB, 0, 0};
    TioLogWriter *writer = tio_log_open_rotating(fixture->path, &policy, NULL); g_assert_nonnull(writer);
    Completion completion = {0}; int fd = tio_log_dup_fd_async(writer, completed, &completion, NULL); g_assert_cmpint(fd, >=, 0);
    /* More than the queue budget: the pipe reader waits for capacity instead
     * of dropping accepted child bytes. Closing the child fd gates callback. */
    gsize length = 5 * MIB + 19; g_autofree guint8 *payload = g_malloc(length);
    for (gsize i = 0; i < length; i++) payload[i] = (guint8)(i * 83);
    gsize offset = 0;
    while (offset < length) { gssize count = write(fd, payload + offset, length - offset); if (count < 0 && errno == EINTR) continue; g_assert_cmpint(count, >, 0); offset += (gsize)count; }
    g_assert_false(completion.done); g_assert_cmpint(close(fd), ==, 0); tio_log_unref(writer);
    await(&completion); verify_join(fixture, payload, length, 6);
}
#endif
static void disabled(Fixture *fixture, gconstpointer data)
{
    (void)data; TioLogRotationPolicy policy = {0, 0, 2};
    g_assert_true(g_file_set_contents(fixture->path, "before", -1, NULL));
    TioLogWriter *writer = tio_log_open_rotating(fixture->path, &policy, NULL); g_assert_nonnull(writer);
    Completion completion = {0}; tio_log_start(writer, FALSE, completed, &completion);
    g_autoptr(GBytes) bytes = g_bytes_new_static("after", 5); g_assert_true(tio_log_enqueue(writer, bytes));
    tio_log_close(writer); tio_log_unref(writer); await(&completion);
    g_autofree gchar *content = NULL; g_assert_true(g_file_get_contents(fixture->path, &content, NULL, NULL)); g_assert_cmpstr(content, ==, "after");
    g_autoptr(GPtrArray) files = parts(fixture); g_assert_cmpuint(files->len, ==, 0);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
#define ADD(name, data, function) g_test_add(name, Fixture, data, setup, function, teardown)
    ADD("/w15/rotation/exact-bytes", NULL, exact_bytes);
    ADD("/w15/rotation/exact-boundary", NULL, exact_boundary);
    ADD("/w15/rotation/hourly", GUINT_TO_POINTER(3600), elapsed);
    ADD("/w15/rotation/daily", GUINT_TO_POINTER(86400), elapsed);
    ADD("/w15/rotation/retained", NULL, retained);
    ADD("/w15/rotation/simultaneous", NULL, simultaneous);
    ADD("/w15/rotation/collision", NULL, collision);
#ifndef G_OS_WIN32
    ADD("/w15/rotation/replaced", NULL, replaced_part);
    ADD("/w15/rotation/child-pipe", NULL, child_pipe);
    ADD("/w15/rotation/child-pipe-error", NULL, child_pipe_error);
#endif
    ADD("/w15/rotation/writer-bytes", NULL, writer_bytes);
    ADD("/w15/rotation/writer-error", NULL, writer_error);
    ADD("/w15/rotation/disabled", NULL, disabled);
    return g_test_run();
}
