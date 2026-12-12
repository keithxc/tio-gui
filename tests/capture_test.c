/* SPDX-License-Identifier: GPL-3.0-only */
#include "capture.h"
#include <glib/gstdio.h>
#include <string.h>
#ifndef G_OS_WIN32
#include <signal.h>
#include <sys/resource.h>
#endif
static void pump(guint ms)
{
    gint64 until = g_get_monotonic_time() + ms * 1000;
    while (g_get_monotonic_time() < until) { g_main_context_iteration(NULL, FALSE); g_usleep(1000); }
}
static void finish(TioCapture *capture)
{
    tio_capture_stop(capture);
    for (guint i = 0; i < 500 && !tio_capture_finished(capture); ++i) pump(10);
    g_assert_true(tio_capture_finished(capture));
}
static void cleanup(const char *directory)
{
    g_autoptr(GDir) dir = g_dir_open(directory, 0, NULL);
    const char *name;
    while ((name = g_dir_read_name(dir))) { g_autofree gchar *path = g_build_filename(directory, name, NULL); g_unlink(path); }
    g_rmdir(directory);
}
typedef struct { guint count; guint8 bytes[256]; } Sink;
static void replayed(TioCaptureKind kind, const guint8 *data, gsize length, gint64 time, gpointer user_data)
{
    Sink *sink = user_data;
    g_assert_cmpuint(kind, ==, sink->count ? TIO_CAPTURE_TX : TIO_CAPTURE_RX);
    g_assert_cmpmem(data, length, sink->bytes, sizeof sink->bytes);
    g_assert_cmpint(time, ==, sink->count ? 100000 : 0);
    ++sink->count;
}
static void roundtrip(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-capture-test-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "session.tio-cap", NULL);
    TioCapture *capture = tio_capture_new(path, 4096, 0, 3, 12288, "115200 8N1", NULL);
    g_assert_nonnull(capture);
    Sink sink = {0};
    for (guint i = 0; i < 256; ++i) sink.bytes[i] = (guint8)i;
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, sink.bytes, 256, 1000000));
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_TX, sink.bytes, 256, 1100000));
    finish(capture);
    g_assert_null(tio_capture_error(capture));
    tio_capture_unref(capture);
    g_autoptr(GError) error = NULL;
    TioReplay *replay = tio_replay_new(path, replayed, &sink, &error);
    g_assert_no_error(error); g_assert_nonnull(replay);
    g_assert_cmpuint(tio_replay_count(replay), ==, 2);
    tio_replay_pause(replay, TRUE); pump(40); g_assert_cmpuint(sink.count, ==, 0);
    tio_replay_speed(replay, 10); tio_replay_pause(replay, FALSE);
    pump(100); g_assert_cmpuint(sink.count, ==, 2); g_assert_true(tio_replay_finished(replay));
    tio_replay_free(replay);
    g_assert_null(tio_capture_new(path, 4096, 0, 3, 12288, "", NULL));
    cleanup(directory);
}
static void rotation(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-rotation-test-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "session.tio-cap", NULL);
    g_autofree gchar *unrelated = g_strconcat(path, ".part9999", NULL);
    g_assert_true(g_file_set_contents(unrelated, "unrelated", -1, NULL));
    TioCapture *capture = tio_capture_new(path, 1024, 0, 2, 2048, "", NULL);
    guint8 bytes[256] = {0};
    for (guint i = 0; i < 20; ++i) g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, bytes, sizeof bytes, i));
    finish(capture); g_assert_null(tio_capture_error(capture));
    g_assert_true(g_file_test(tio_capture_path(capture), G_FILE_TEST_EXISTS));
    g_assert_true(g_file_test(unrelated, G_FILE_TEST_EXISTS));
    g_autoptr(GDir) dir = g_dir_open(directory, 0, NULL);
    guint count = 0; const char *name; guint64 total = 0;
    while ((name = g_dir_read_name(dir))) {
        if (g_str_has_suffix(name, "9999")) continue;
        g_autofree gchar *file = g_build_filename(directory, name, NULL);
        GStatBuf info; g_stat(file, &info); total += (guint64)info.st_size; ++count;
    }
    g_assert_cmpuint(count, <=, 2); g_assert_cmpuint(total, <=, 2048);
    tio_capture_unref(capture); cleanup(directory);
}
static void retention_replacement(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-capture-retention-test-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "session.tio-cap", NULL);
    g_autofree gchar *moved = g_build_filename(directory, "kept.tiocap", NULL);
    TioCapture *capture = tio_capture_new(path, 1024, 0, 1, 1024, "", NULL);
    g_assert_nonnull(capture);
    const guint8 bytes[256] = {0};
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, bytes, sizeof bytes, 0));
    pump(50);
    g_assert_cmpint(g_rename(path, moved), ==, 0);
    g_assert_true(g_file_set_contents(path, "keep this user replacement", -1, NULL));
    for (guint i = 0; i < 4; ++i)
        g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, bytes, sizeof bytes, i + 1));
    finish(capture);
    g_assert_nonnull(tio_capture_error(capture));
    g_autofree gchar *contents = NULL;
    g_assert_true(g_file_get_contents(path, &contents, NULL, NULL));
    g_assert_cmpstr(contents, ==, "keep this user replacement");
    g_assert_true(g_file_test(moved, G_FILE_TEST_EXISTS));
    tio_capture_unref(capture); cleanup(directory);
}
static void failures(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-capture-fail-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "queue.tiocap", NULL);
    TioCapture *capture = tio_capture_new(path, 1024 * 1024, 0, 2, 2097152, "", NULL);
    guint8 bytes[65536] = {0};
    guint accepted = 0;
    while (tio_capture_record(capture, TIO_CAPTURE_RX, bytes, sizeof bytes, 0)) ++accepted;
    g_assert_cmpuint(accepted, <, 130);
    finish(capture); g_assert_nonnull(tio_capture_error(capture));
    tio_capture_unref(capture);
    g_autofree gchar *rotating = g_build_filename(directory, "time.tiocap", NULL);
    capture = tio_capture_new(rotating, 4096, 1, 2, 8192, "", NULL);
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, bytes, 1, 0));
    pump(1100);
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, bytes, 1, 1));
    finish(capture); g_assert_null(tio_capture_error(capture));
    g_assert_true(g_str_has_suffix(tio_capture_path(capture), ".part0001"));
    tio_capture_unref(capture);
    g_autofree gchar *collision = g_build_filename(directory, "collision.tiocap", NULL);
    g_autofree gchar *next = g_strconcat(collision, ".part0001", NULL);
    g_assert_true(g_file_set_contents(next, "do not overwrite", -1, NULL));
    capture = tio_capture_new(collision, 1024, 0, 2, 2048, "", NULL);
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, bytes, 2048, 0));
    finish(capture); g_assert_nonnull(tio_capture_error(capture));
    g_autofree gchar *preserved = NULL;
    g_assert_true(g_file_get_contents(next, &preserved, NULL, NULL));
    g_assert_cmpstr(preserved, ==, "do not overwrite");
    tio_capture_unref(capture);
    cleanup(directory);
}
static void malformed(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-replay-bad-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "bad.tiocap", NULL);
    const char *samples[] = {"", "{}\n", "{\"format\":\"tio-gui-capture\",\"version\":1}\n{\"t\":0,\"kind\":0,\"data\":\"!!!!\"}\n",
        "{\"format\":\"tio-gui-capture\",\"version\":1}\n{\"t\":0,\"kind\":0,\"data\":\"AAAA\"}"};
    for (guint i = 0; i < G_N_ELEMENTS(samples); ++i) {
        g_assert_true(g_file_set_contents(path, samples[i], -1, NULL));
        g_assert_null(tio_replay_new(path, replayed, NULL, NULL));
    }
    cleanup(directory);
}

typedef struct { TioReplay *replay; guint calls; gboolean close; } ReplayControl;
static void controlled_event(TioCaptureKind kind, const guint8 *data, gsize length, gint64 stamp, gpointer user_data)
{
    (void)kind; (void)stamp;
    ReplayControl *control = user_data;
    ++control->calls;
    if (control->close) g_clear_pointer(&control->replay, tio_replay_free);
    else tio_replay_pause(control->replay, TRUE);
    g_assert_cmpmem(data, length, "A", 1);
}
static void callback_control(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-replay-control-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "control.tiocap", NULL);
    TioCapture *capture = tio_capture_new(path, 4096, 0, 2, 8192, "", NULL);
    for (guint i = 0; i < 3; ++i)
        g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, (const guint8 *)"A", 1, 0));
    finish(capture);
    tio_capture_unref(capture);
    g_assert_null(tio_replay_load(path, NULL, NULL, NULL));
    ReplayControl control = {0};
    control.replay = tio_replay_new(path, controlled_event, &control, NULL);
    pump(60);
    g_assert_cmpuint(control.calls, ==, 1);
    control.close = TRUE;
    tio_replay_pause(control.replay, FALSE);
    pump(60);
    g_assert_cmpuint(control.calls, ==, 2);
    g_assert_null(control.replay);
    cleanup(directory);
}
static void admission_drains(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-capture-admission-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "admission.tiocap", NULL);
    TioCapture *capture = tio_capture_new(path, 4096, 0, 2, 8192, "", NULL);
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, (const guint8 *)"A", 1, 0));
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, (const guint8 *)"A", 1, 0));
    g_assert_false(tio_capture_record(capture, TIO_CAPTURE_RX, NULL, 1, 0));
    finish(capture);
    g_assert_nonnull(tio_capture_error(capture));
    tio_capture_unref(capture);
    ReplayControl control = {0};
    control.replay = tio_replay_load(path, controlled_event, &control, NULL);
    g_assert_nonnull(control.replay);
    g_assert_cmpuint(tio_replay_count(control.replay), ==, 2);
    tio_replay_free(control.replay);
    cleanup(directory);
}

typedef struct { guint count; gint64 stamps[32], wall[32]; TioCaptureKind kinds[32]; GByteArray *bytes; } Events;
static void collect(TioCaptureKind kind, const guint8 *bytes, gsize length, gint64 time, gpointer data)
{
    Events *events = data;
    g_assert_cmpuint(events->count, <, 32);
    events->stamps[events->count] = time;
    events->wall[events->count] = g_get_monotonic_time();
    events->kinds[events->count++] = kind;
    if (events->bytes) g_byte_array_append(events->bytes, bytes, (guint)length);
}
static void assert_bad(const char *path)
{
    g_autoptr(GError) error = NULL;
    Events events = {0};
    g_assert_null(tio_replay_load(path, collect, &events, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
    g_assert_cmpuint(events.count, ==, 0); /* No partial callback on failed admission. */
}
static void legacy(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-legacy-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "old.tiocap", NULL);
    const char *text = "{\"format\":\"tio-gui-capture\",\"version\":1,\"metadata\":\"legacy\"}\n"
        "{\"t\":1700000000000000,\"kind\":0,\"data\":\"AAH/\"}\n"
        "{\"t\":1700000000000010,\"kind\":5,\"data\":\"\"}\n";
    g_assert_true(g_file_set_contents(path, text, -1, NULL));
    Events events = {.bytes = g_byte_array_new()};
    TioReplay *replay = tio_replay_load(path, collect, &events, NULL);
    g_assert_nonnull(replay);
    g_assert_true(tio_replay_step(replay));
    g_assert_true(tio_replay_step(replay));
    g_assert_false(tio_replay_step(replay));
    g_assert_cmpint(events.stamps[0], ==, 1700000000000000);
    g_assert_cmpint(events.stamps[1], ==, 1700000000000010);
    const guint8 bytes[] = {0, 1, 255};
    g_assert_cmpmem(events.bytes->data, events.bytes->len, bytes, sizeof bytes);
    g_byte_array_unref(events.bytes);
    tio_replay_free(replay);
    cleanup(directory);
}
/* Reference checksums computed independently with Python zlib.crc32. */
static void crc_reference(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-crc-reference-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "reference.tio-cap", NULL);
    const char *text =
        "{\"format\":\"tio-gui-capture\",\"version\":2,\"clock\":\"relative-monotonic-us\",\"metadata\":\"\",\"crc32\":1433250885}\n"
        "{\"t\":0,\"kind\":0,\"data\":\"MTIzNDU2Nzg5\",\"crc32\":1201416517}\n"
        "{\"end\":true,\"records\":1,\"stream_crc32\":848891658,\"crc32\":2626781827}\n";
    g_assert_true(g_file_set_contents(path, text, -1, NULL));
    Events events = {.bytes = g_byte_array_new()};
    TioReplay *replay = tio_replay_load(path, collect, &events, NULL);
    g_assert_nonnull(replay); g_assert_true(tio_replay_step(replay));
    g_assert_true(tio_replay_finished(replay));
    g_assert_cmpmem(events.bytes->data, events.bytes->len, "123456789", 9);
    g_byte_array_unref(events.bytes); tio_replay_free(replay);
    cleanup(directory);
}
static void integrity(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-integrity-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "complete.tio-cap", NULL);
    g_autofree gchar *bad = g_build_filename(directory, "bad.tio-cap", NULL);
    TioCapture *capture = tio_capture_new(path, 4096, 0, 2, 8192, "metadata", NULL);
    for (guint kind = TIO_CAPTURE_RX; kind <= TIO_CAPTURE_LINES; ++kind)
        g_assert_true(tio_capture_record(capture, (TioCaptureKind)kind, (const guint8 *)"A", 1, 9000000 + kind * 100));
    finish(capture);
    g_assert_null(tio_capture_error(capture));
    tio_capture_unref(capture);
    g_autofree gchar *text = NULL; gsize length;
    g_assert_true(g_file_get_contents(path, &text, &length, NULL));
    Events events = {0};
    TioReplay *replay = tio_replay_load(path, collect, &events, NULL);
    g_assert_nonnull(replay);
    while (tio_replay_step(replay)) {}
    g_assert_cmpuint(events.count, ==, 7);
    for (guint i = 0; i < events.count; ++i) {
        g_assert_cmpuint(events.kinds[i], ==, i);
        g_assert_cmpint(events.stamps[i], ==, i * 100);
    }
    tio_replay_free(replay);
    /* Every proper prefix is invalid: includes partial bytes, header-only,
     * complete event boundaries, and a missing final footer newline. */
    for (gsize cut = 0; cut < length; ++cut) {
        g_assert_true(g_file_set_contents(bad, text, (gssize)cut, NULL));
        assert_bad(bad);
    }
    /* Syntactically valid payload/header/timestamp edits must fail CRC. */
    const char *needles[] = {"metadata", "\"t\":100", "QQ==", "\"records\":7", "\"stream_crc32\":"};
    for (guint i = 0; i < G_N_ELEMENTS(needles); ++i) {
        g_autofree gchar *copy = g_strdup(text);
        char *found = strstr(copy, needles[i]);
        g_assert_nonnull(found);
        if (i == 0 || i == 2) *found = 'Z';
        else { found += strlen(needles[i]) - (i == 4 ? 0 : 1); *found = *found == '9' ? '8' : '9'; }
        g_assert_true(g_file_set_contents(bad, copy, (gssize)length, NULL));
        assert_bad(bad);
    }
    /* Deleting or duplicating an otherwise complete record fails the footer
     * stream count/checksum even though that record's own CRC still matches. */
    char *first = strchr(text, '\n') + 1, *second = strchr(first, '\n') + 1;
    g_autofree gchar *removed = g_strdup_printf("%.*s%s", (int)(first - text), text, second);
    g_assert_true(g_file_set_contents(bad, removed, -1, NULL)); assert_bad(bad);
    g_autofree gchar *duplicate = g_strdup_printf("%.*s%.*s%s", (int)(second - text), text, (int)(second - first), first, second);
    g_assert_true(g_file_set_contents(bad, duplicate, -1, NULL)); assert_bad(bad);
    g_autofree gchar *appended = g_strconcat(text, "{}\n", NULL);
    g_assert_true(g_file_set_contents(bad, appended, -1, NULL)); assert_bad(bad);
    cleanup(directory);
}
static void sealed_rotation(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-sealed-parts-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "rotate.tio-cap", NULL);
    g_autofree gchar *bad = g_build_filename(directory, "truncated", NULL);
    TioCapture *capture = tio_capture_new(path, 1024, 0, 20, 20480, "", NULL);
    guint8 payload[1700];
    for (guint i = 0; i < sizeof payload; ++i) payload[i] = (guint8)i;
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, payload, sizeof payload, 6000000));
    finish(capture); g_assert_null(tio_capture_error(capture));
    tio_capture_unref(capture);
    Events events = {.bytes = g_byte_array_new()};
    guint part_count = 0;
    for (guint i = 0; i < 20; ++i) {
        g_autofree gchar *part = i ? g_strdup_printf("%s.part%04u", path, i) : g_strdup(path);
        if (!g_file_test(part, G_FILE_TEST_EXISTS)) break;
        ++part_count;
        g_autofree gchar *text = NULL; gsize length;
        g_assert_true(g_file_get_contents(part, &text, &length, NULL));
        g_assert_cmpuint(length, <=, 1024);
        TioReplay *replay = tio_replay_load(part, collect, &events, NULL);
        g_assert_nonnull(replay);
        while (tio_replay_step(replay)) {}
        tio_replay_free(replay);
        char *footer = strstr(text, "{\"end\":");
        g_assert_nonnull(footer);
        g_assert_true(g_file_set_contents(bad, text, footer - text, NULL));
        assert_bad(bad);
    }
    g_assert_cmpuint(part_count, >, 1);
    g_assert_cmpmem(events.bytes->data, events.bytes->len, payload, sizeof payload);
    for (guint i = 0; i < events.count; ++i) g_assert_cmpint(events.stamps[i], ==, 0);
    g_byte_array_unref(events.bytes);
    cleanup(directory);
}
static void empty_and_unfinished(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-empty-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "empty.tio-cap", NULL);
    TioCapture *capture = tio_capture_new(path, 4096, 0, 1, 4096, "", NULL);
    pump(40);
    assert_bad(path); /* An active recording is explicitly incomplete. */
    finish(capture);
    tio_capture_unref(capture);
    Events events = {0};
    TioReplay *replay = tio_replay_load(path, collect, &events, NULL);
    g_assert_nonnull(replay); g_assert_true(tio_replay_finished(replay));
    g_assert_false(tio_replay_step(replay)); tio_replay_free(replay);
    cleanup(directory);
}
static void line_snapshots(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-capture-lines-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "lines.tio-cap", NULL);
    TioCapture *capture = tio_capture_new(path, 4096, 0, 1, 4096, "", NULL);
    tio_capture_lines(capture, 3, 1, 3, 100000);
    tio_capture_lines(capture, 3, 1, 3, 110000); /* unchanged */
    tio_capture_lines(capture, 3, 2, 3, 120000);
    tio_capture_lines(capture, 0, 0, 0, 130000); /* unknown: never claims Low */
    tio_capture_lines(capture, 3, 2, 3, 140000); /* confirmed again */
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, NULL, 0, 135000)); /* older dispatch clamps */
    finish(capture); tio_capture_unref(capture);
    Events events = {0};
    TioReplay *replay = tio_replay_load(path, collect, &events, NULL);
    g_assert_nonnull(replay);
    while (tio_replay_step(replay)) {}
    g_assert_cmpuint(events.count, ==, 4);
    for (guint i = 0; i < 3; ++i) g_assert_cmpuint(events.kinds[i], ==, TIO_CAPTURE_LINES);
    g_assert_cmpint(events.stamps[0], ==, 0);
    g_assert_cmpint(events.stamps[1], ==, 20000);
    g_assert_cmpint(events.stamps[2], ==, 40000);
    g_assert_cmpint(events.stamps[3], ==, 40000);
    tio_replay_free(replay); cleanup(directory);
}
static void timing(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-replay-timing-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "timing.tio-cap", NULL);
    TioCapture *capture = tio_capture_new(path, 4096, 0, 1, 4096, "", NULL);
    for (guint i = 0; i < 4; ++i)
        g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, (const guint8 *)"A", 1, 123000000 + i * 400000));
    finish(capture); tio_capture_unref(capture);
    Events events = {0};
    TioReplay *replay = tio_replay_load(path, collect, &events, NULL);
    g_assert_nonnull(replay);
    g_assert_true(tio_replay_step(replay));
    pump(60); g_assert_cmpuint(events.count, ==, 1);
    tio_replay_speed(replay, 1); tio_replay_pause(replay, FALSE);
    pump(100); g_assert_cmpuint(events.count, ==, 1);
    tio_replay_pause(replay, TRUE); pump(100);
    g_assert_cmpuint(events.count, ==, 1); /* pause doesn't consume virtual time */
    tio_replay_speed(replay, 5); tio_replay_pause(replay, FALSE);
    pump(30); g_assert_cmpuint(events.count, ==, 1); /* 250 ms virtual < 400 */
    pump(70); g_assert_cmpuint(events.count, ==, 2);
    tio_replay_pause(replay, TRUE); pump(80); g_assert_cmpuint(events.count, ==, 2);
    g_assert_true(tio_replay_step(replay)); /* jump to exactly the next timestamp */
    g_assert_cmpint(events.stamps[2], ==, 800000);
    gint64 resumed = g_get_monotonic_time();
    tio_replay_speed(replay, 1); tio_replay_pause(replay, FALSE);
    pump(150); g_assert_cmpuint(events.count, ==, 3);
    pump(350); g_assert_cmpuint(events.count, ==, 4);
    g_assert_cmpint(events.wall[3] - resumed, >=, 350000);
    g_assert_true(tio_replay_finished(replay)); g_assert_false(tio_replay_step(replay));
    tio_replay_free(replay); cleanup(directory);
}
static void step_callback_close(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-step-close-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "close.tio-cap", NULL);
    TioCapture *capture = tio_capture_new(path, 4096, 0, 1, 4096, "", NULL);
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, (const guint8 *)"A", 1, 100));
    finish(capture); tio_capture_unref(capture);
    ReplayControl control = {.close = TRUE};
    control.replay = tio_replay_load(path, controlled_event, &control, NULL);
    g_assert_nonnull(control.replay);
    g_assert_true(tio_replay_step(control.replay));
    g_assert_null(control.replay); g_assert_cmpuint(control.calls, ==, 1);
    cleanup(directory);
}
static void footer_io_failure(void)
{
#ifndef G_OS_WIN32
    if (!g_test_subprocess()) {
        g_test_trap_subprocess(NULL, 8 * G_TIME_SPAN_SECOND, 0);
        g_test_trap_assert_passed();
        return;
    }
    g_autofree gchar *directory = g_dir_make_tmp("tio-footer-failure-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "full.tio-cap", NULL);
    TioCapture *capture = tio_capture_new(path, 4096, 0, 1, 4096, "", NULL);
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, (const guint8 *)"A", 1, 0));
    pump(200);
    g_autofree gchar *contents = NULL; gsize size;
    g_assert_true(g_file_get_contents(path, &contents, &size, NULL));
    g_assert_nonnull(strstr(contents, "\"data\":\"QQ==\""));
    /* Permit already-written events, but no footer byte. This exercises an
     * actual asynchronous write failure without changing the user's disk. */
    struct rlimit previous, limited;
    g_assert_cmpint(getrlimit(RLIMIT_FSIZE, &previous), ==, 0);
    limited = previous; limited.rlim_cur = (rlim_t)size;
    g_assert_true(signal(SIGXFSZ, SIG_IGN) != SIG_ERR);
    g_assert_cmpint(setrlimit(RLIMIT_FSIZE, &limited), ==, 0);
    finish(capture);
    g_assert_cmpint(setrlimit(RLIMIT_FSIZE, &previous), ==, 0);
    g_assert_nonnull(tio_capture_error(capture));
    tio_capture_unref(capture);
    assert_bad(path);
    cleanup(directory);
#else
    g_test_skip("Requires POSIX per-process file size limits");
#endif
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/capture/exact-bytes-replay-pause-speed", roundtrip);
    g_test_add_func("/capture/rotation-retention", rotation);
    g_test_add_func("/capture/retention-replacement", retention_replacement);
    g_test_add_func("/capture/malformed", malformed);
    g_test_add_func("/capture/overflow-time-rotation-collision", failures);
    g_test_add_func("/capture/callback-control", callback_control);
    g_test_add_func("/capture/admission-drains", admission_drains);
    g_test_add_func("/capture/legacy-v1-readability", legacy);
    g_test_add_func("/capture/crc-independent-reference", crc_reference);
    g_test_add_func("/capture/crc-and-every-truncated-prefix", integrity);
    g_test_add_func("/capture/sealed-rotation-large-write", sealed_rotation);
    g_test_add_func("/capture/empty-and-unfinished", empty_and_unfinished);
    g_test_add_func("/capture/confirmed-line-snapshots", line_snapshots);
    g_test_add_func("/capture/step-1x-5x-pause-timing", timing);
    g_test_add_func("/capture/step-callback-close", step_callback_close);
    g_test_add_func("/capture/footer-write-failure-finishes", footer_io_failure);
    return g_test_run();
}
