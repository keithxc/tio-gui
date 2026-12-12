/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include "desktop_capture_baud.h"
#include <glib/gstdio.h>
#include <string.h>
#ifdef __linux__
/* Do not include libc termios/pty headers alongside the kernel ABI. */
#include <asm/termbits.h>
#include <asm/ioctls.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <errno.h>
#include <stdlib.h>
#include <unistd.h>
#endif

#if defined(__linux__) && defined(TCGETS2) && defined(TCSETS2)
typedef struct { int master, serial, borrowed; } Pty;
typedef struct {
    TioCapture *capture;
    gchar *path;
    gint64 origin, earliest[16], latest[16];
    guint baud[16], count, seen;
    gboolean saw_connect;
} Recording;

static Pty pty_new(void)
{
    Pty pty;
    pty.master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    g_assert_cmpint(pty.master, >=, 0);
    g_assert_cmpint(grantpt(pty.master), ==, 0);
    g_assert_cmpint(unlockpt(pty.master), ==, 0);
    char *path = ptsname(pty.master);
    g_assert_nonnull(path);
    pty.serial = open(path, O_RDWR | O_NOCTTY | O_CLOEXEC);
    g_assert_cmpint(pty.serial, >=, 0);
    /* Model the existing polling caller: a borrowed copy of an open serial fd. */
    pty.borrowed = fcntl(pty.serial, F_DUPFD_CLOEXEC, 3);
    g_assert_cmpint(pty.borrowed, >=, 0);
    return pty;
}

static void pty_free(Pty *pty)
{
    g_assert_cmpint(close(pty->borrowed), ==, 0);
    g_assert_cmpint(close(pty->serial), ==, 0);
    g_assert_cmpint(close(pty->master), ==, 0);
}

static struct termios2 settings(int fd)
{
    struct termios2 actual = {0};
    g_assert_cmpint(ioctl(fd, TCGETS2, &actual), ==, 0);
    return actual;
}

static gboolean set_rate(Pty *pty, tcflag_t flag, guint baud)
{
    struct termios2 value = settings(pty->serial);
    value.c_cflag = (value.c_cflag & ~(CBAUD | CIBAUD)) | flag;
    value.c_ispeed = value.c_ospeed = baud;
    if (ioctl(pty->serial, TCSETS2, &value) < 0) return FALSE;
    value = settings(pty->serial);
    return value.c_ospeed == baud;
}

static void assert_settings(int fd, const struct termios2 *expected)
{
    struct termios2 actual = settings(fd);
    g_assert_cmpuint(actual.c_iflag, ==, expected->c_iflag);
    g_assert_cmpuint(actual.c_oflag, ==, expected->c_oflag);
    g_assert_cmpuint(actual.c_cflag, ==, expected->c_cflag);
    g_assert_cmpuint(actual.c_lflag, ==, expected->c_lflag);
    g_assert_cmpuint(actual.c_line, ==, expected->c_line);
    g_assert_cmpmem(actual.c_cc, sizeof actual.c_cc, expected->c_cc, sizeof expected->c_cc);
    g_assert_cmpuint(actual.c_ispeed, ==, expected->c_ispeed);
    g_assert_cmpuint(actual.c_ospeed, ==, expected->c_ospeed);
}

static Recording recording_new(const char *directory, const char *name)
{
    Recording recording = {0};
    recording.path = g_build_filename(directory, name, NULL);
    g_autoptr(GError) error = NULL;
    recording.capture = tio_capture_new(recording.path, 8192, 0, 1, 8192, "", &error);
    g_assert_no_error(error);
    g_assert_nonnull(recording.capture);
    /* A known monotonic origin lets replay verify the sampler's real clock. */
    recording.origin = g_get_monotonic_time();
    g_assert_true(tio_capture_record(recording.capture, TIO_CAPTURE_CONNECT,
                                    NULL, 0, recording.origin));
    return recording;
}

static void sample(Recording *recording, TioDesktopCaptureBaud *state,
                   int fd, guint baud, gboolean emitted)
{
    gint64 before = g_get_monotonic_time();
    gboolean result = tio_desktop_capture_baud_sample(state, recording->capture, fd);
    gint64 after = g_get_monotonic_time();
    g_assert_cmpint(result, ==, emitted);
    if (!emitted) return;
    guint index = recording->count++;
    g_assert_cmpuint(index, <, G_N_ELEMENTS(recording->baud));
    recording->baud[index] = baud;
    recording->earliest[index] = before - recording->origin;
    recording->latest[index] = after - recording->origin;
}

static void sample_unchanged_settings(Recording *recording, TioDesktopCaptureBaud *state,
                                     Pty *pty, guint baud, gboolean emitted)
{
    struct termios2 before = settings(pty->serial);
    int flags = fcntl(pty->borrowed, F_GETFL), fd_flags = fcntl(pty->borrowed, F_GETFD);
    g_assert_cmpint(flags, >=, 0);
    g_assert_cmpint(fd_flags, >=, 0);
    sample(recording, state, pty->borrowed, baud, emitted);
    assert_settings(pty->serial, &before);
    g_assert_cmpint(fcntl(pty->borrowed, F_GETFL), ==, flags);
    g_assert_cmpint(fcntl(pty->borrowed, F_GETFD), ==, fd_flags);
}

static void finish(Recording *recording)
{
    tio_capture_stop(recording->capture);
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (!tio_capture_finished(recording->capture) && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_true(tio_capture_finished(recording->capture));
    g_assert_null(tio_capture_error(recording->capture));
}

static void replayed(TioCaptureKind kind, const guint8 *data, gsize length,
                     gint64 time_us, gpointer user_data)
{
    Recording *recording = user_data;
    if (!recording->saw_connect) {
        g_assert_cmpint(kind, ==, TIO_CAPTURE_CONNECT);
        g_assert_cmpuint(length, ==, 0);
        g_assert_cmpint(time_us, ==, 0);
        recording->saw_connect = TRUE;
        return;
    }
    guint index = recording->seen++;
    g_assert_cmpuint(index, <, recording->count);
    g_assert_cmpint(kind, ==, TIO_CAPTURE_PARAMETERS);
    g_autofree gchar *expected = g_strdup_printf("baud=%u (driver reported)", recording->baud[index]);
    g_assert_cmpmem(data, length, expected, strlen(expected));
    g_assert_cmpint(time_us, >=, recording->earliest[index]);
    g_assert_cmpint(time_us, <=, recording->latest[index]);
}

static void check_replay(Recording *recording)
{
    g_autoptr(GError) error = NULL;
    TioReplay *replay = tio_replay_load(recording->path, replayed, recording, &error);
    g_assert_no_error(error);
    g_assert_nonnull(replay);
    g_assert_cmpuint(tio_replay_count(replay), ==, recording->count + 1);
    while (tio_replay_step(replay)) {}
    g_assert_true(recording->saw_connect);
    g_assert_cmpuint(recording->seen, ==, recording->count);
    tio_replay_free(replay);
}

static void recording_clear(Recording *recording)
{
    g_clear_pointer(&recording->capture, tio_capture_unref);
    g_clear_pointer(&recording->path, g_free);
}

static void cleanup(const char *directory)
{
    g_autoptr(GDir) dir = g_dir_open(directory, 0, NULL);
    g_assert_nonnull(dir);
    const char *name;
    while ((name = g_dir_read_name(dir))) {
        g_autofree gchar *path = g_build_filename(directory, name, NULL);
        g_assert_cmpint(g_unlink(path), ==, 0);
    }
    g_assert_cmpint(g_rmdir(directory), ==, 0);
}

static void snapshots(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-desktop-baud-XXXXXX", NULL);
    g_assert_nonnull(directory);
    Pty pty = pty_new();
    g_assert_true(set_rate(&pty, B9600, 9600));
    Recording recording = recording_new(directory, "snapshots.tiocap");
    TioDesktopCaptureBaud state = {0};
    /* Failed ioctl before the first observation must not invent a value. */
    int pipes[2];
    g_assert_cmpint(pipe(pipes), ==, 0);
    sample(&recording, &state, pipes[0], 0, FALSE); /* ENOTTY */
    g_assert_false(state.have_baud);
    sample_unchanged_settings(&recording, &state, &pty, 9600, TRUE);
    sample_unchanged_settings(&recording, &state, &pty, 9600, FALSE);
    sample(&recording, &state, -1, 0, FALSE); /* EBADF */
    sample_unchanged_settings(&recording, &state, &pty, 9600, FALSE);
    g_assert_true(set_rate(&pty, B115200, 115200));
    sample(&recording, &state, pipes[0], 0, FALSE);
    sample_unchanged_settings(&recording, &state, &pty, 115200, TRUE);
    sample_unchanged_settings(&recording, &state, &pty, 115200, FALSE);
    /* An input-only rate change must not be logged as an output baud change. */
    struct termios2 split = settings(pty.serial);
    split.c_cflag = (split.c_cflag & ~CIBAUD) | (B9600 << IBSHIFT);
    split.c_ispeed = 9600;
    g_assert_cmpint(ioctl(pty.serial, TCSETS2, &split), ==, 0);
    split = settings(pty.serial);
    g_assert_cmpuint(split.c_ispeed, ==, 9600);
    g_assert_cmpuint(split.c_ospeed, ==, 115200);
    sample_unchanged_settings(&recording, &state, &pty, 115200, FALSE);
    g_assert_true(set_rate(&pty, B0, 0));
    sample_unchanged_settings(&recording, &state, &pty, 0, TRUE);
    sample_unchanged_settings(&recording, &state, &pty, 0, FALSE);
    /* A new serial session on the same capture needs an initial snapshot. */
    tio_desktop_capture_baud_reset(&state);
    sample_unchanged_settings(&recording, &state, &pty, 0, TRUE);
    /* No active capture: clear identity even without a usable borrowed fd. */
    g_assert_false(tio_desktop_capture_baud_sample(&state, NULL, -1));
    g_assert_null(state.capture);
    sample_unchanged_settings(&recording, &state, &pty, 0, TRUE);
    finish(&recording);
    /* A finished capture must return before even attempting the invalid fd. */
    errno = E2BIG;
    g_assert_false(tio_desktop_capture_baud_sample(&state, recording.capture, -1));
    g_assert_cmpint(errno, ==, E2BIG);
    sample_unchanged_settings(&recording, &state, &pty, 0, FALSE);
    g_assert_null(state.capture);
    g_assert_false(state.have_baud);
    check_replay(&recording);
    recording_clear(&recording);
    g_assert_cmpint(close(pipes[0]), ==, 0);
    g_assert_cmpint(close(pipes[1]), ==, 0);
    pty_free(&pty);
    cleanup(directory);
}

static void capture_restart(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-desktop-baud-restart-XXXXXX", NULL);
    g_assert_nonnull(directory);
    Pty pty = pty_new();
    g_assert_true(set_rate(&pty, B19200, 19200));
    TioDesktopCaptureBaud state = {0};
    Recording first = recording_new(directory, "first.tiocap");
    sample_unchanged_settings(&first, &state, &pty, 19200, TRUE);
    finish(&first);
    check_replay(&first);
    recording_clear(&first);
    /* Simulate stop + restart entirely between UI ticks. The sampler's ref
     * keeps the old object alive until a distinct recording replaces it. */
    g_assert_nonnull(state.capture);
    g_assert_true(tio_capture_finished(state.capture));
    Recording second = recording_new(directory, "second.tiocap");
    g_assert_true(state.capture != second.capture);
    sample_unchanged_settings(&second, &state, &pty, 19200, TRUE);
    sample_unchanged_settings(&second, &state, &pty, 19200, FALSE);
    tio_capture_stop(second.capture);
    g_assert_true(set_rate(&pty, B38400, 38400));
    /* Stopping with asynchronous writes pending also admits no new event. */
    sample_unchanged_settings(&second, &state, &pty, 38400, FALSE);
    g_assert_null(state.capture);
    finish(&second);
    check_replay(&second);
    g_assert_false(tio_desktop_capture_baud_sync(&state, second.capture));
    recording_clear(&second);
    pty_free(&pty);
    cleanup(directory);
}

static void custom_rate(void)
{
#ifdef BOTHER
    Pty pty = pty_new();
    const guint baud = 123457; /* Deliberately outside the standard speed table. */
    if (!set_rate(&pty, BOTHER, baud)) {
        pty_free(&pty);
        g_test_skip("PTY does not preserve this exact BOTHER output rate");
        return;
    }
    g_autofree gchar *directory = g_dir_make_tmp("tio-desktop-baud-custom-XXXXXX", NULL);
    g_assert_nonnull(directory);
    Recording recording = recording_new(directory, "custom.tiocap");
    TioDesktopCaptureBaud state = {0};
    sample_unchanged_settings(&recording, &state, &pty, baud, TRUE);
    sample_unchanged_settings(&recording, &state, &pty, baud, FALSE);
    finish(&recording);
    check_replay(&recording);
    tio_desktop_capture_baud_reset(&state);
    recording_clear(&recording);
    pty_free(&pty);
    cleanup(directory);
#else
    g_test_skip("Linux kernel headers do not expose BOTHER");
#endif
}
#else
static void unavailable(void)
{
    TioDesktopCaptureBaud state = {0};
    g_assert_false(tio_desktop_capture_baud_sample(&state, NULL, -1));
    tio_desktop_capture_baud_reset(&state);
    g_test_skip("Real PTY baud sampling requires Linux TCGETS2/TCSETS2");
}
#endif

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
#if defined(__linux__) && defined(TCGETS2) && defined(TCSETS2)
    g_test_add_func("/desktop-capture-baud/linux-pty-snapshots", snapshots);
    g_test_add_func("/desktop-capture-baud/capture-restart", capture_restart);
    g_test_add_func("/desktop-capture-baud/exact-custom-rate", custom_rate);
#else
    g_test_add_func("/desktop-capture-baud/unavailable", unavailable);
#endif
    return g_test_run();
}
