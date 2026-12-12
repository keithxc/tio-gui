/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "win_bench_xmodem.h"
#include <glib/gstdio.h>
#include <gio/gio.h>
#include <stdio.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef G_OS_WIN32
#include <io.h>
#define close_fd _close
#define stream_fdopen _fdopen
#else
#include <unistd.h>
#define close_fd close
#define stream_fdopen fdopen
#endif
#ifndef O_BINARY
#define O_BINARY 0
#endif
#define RX_LIMIT (256 * 1024)
#define WRITE_TIMEOUT_US (10 * G_TIME_SPAN_SECOND)

typedef struct { GBytes *bytes; gint64 stamp; gsize offset; } Input;
struct _WinXmodem {
    gint refs;
    GMutex mutex;
    GCond wake;
    GQueue rx;
    gsize queued, confirmed;
    GBytes *out;
    gboolean cancel, abort, done, success;
    guint64 bytes, blocks;
    gchar *message, *path;
    TioXmodemOptions options;
    FILE *file; /* Worker only. */
};
static void input_free(gpointer data)
{ Input *input = data; g_bytes_unref(input->bytes); g_free(input); }
void win_xmodem_unref(WinXmodem *job)
{
    if (!job || !g_atomic_int_dec_and_test(&job->refs)) return;
    g_queue_clear_full(&job->rx, input_free); g_clear_pointer(&job->out, g_bytes_unref);
    g_mutex_clear(&job->mutex); g_cond_clear(&job->wake);
    g_free(job->message); g_free(job->path); g_free(job);
}
static int read_file(void *data, uint8_t *bytes, size_t capacity)
{
    WinXmodem *job = data;
    size_t size = fread(bytes, 1, capacity, job->file);
    return ferror(job->file) ? -1 : (int)size;
}
static int write_file(void *data, const uint8_t *bytes, size_t size)
{
    WinXmodem *job = data;
    return fwrite(bytes, 1, size, job->file) != size;
}
static gboolean prepare(WinXmodem *job, gchar **temporary, gchar **error)
{
    int fd;
    if (job->options.receive) {
        g_autofree gchar *candidate = g_strconcat(job->path, ".part-XXXXXX", NULL);
        fd = g_mkstemp_full(candidate, O_RDWR | O_BINARY, 0600);
        if (fd >= 0) *temporary = g_steal_pointer(&candidate);
    } else {
        int flags = O_RDONLY | O_BINARY;
#ifndef G_OS_WIN32
        flags |= O_NONBLOCK;
#endif
        fd = g_open(job->path, flags, 0);
    }
    if (fd < 0) {
        *error = g_strdup(g_strerror(errno));
        g_clear_pointer(temporary, g_free);
        return FALSE;
    }
#ifdef G_OS_WIN32
    struct _stat64 info;
    gboolean regular = _fstat64(fd, &info) == 0 && (info.st_mode & _S_IFMT) == _S_IFREG;
#else
    struct stat info;
    gboolean regular = fstat(fd, &info) == 0 && S_ISREG(info.st_mode);
#endif
    if (!regular || info.st_size < 0 || (guint64)info.st_size > job->options.max_bytes) {
        close_fd(fd); *error = g_strdup("Choose a regular file up to 64 MiB"); return FALSE;
    }
    job->file = stream_fdopen(fd, job->options.receive ? "wb" : "rb");
    if (!job->file) { close_fd(fd); *error = g_strdup(g_strerror(errno)); return FALSE; }
    return TRUE;
}
static gpointer worker(gpointer data)
{
    WinXmodem *job = data; TioXmodem engine = {0};
    g_autofree gchar *temporary = NULL, *error = NULL;
    Input *input = NULL;
    gboolean success = FALSE, waiting = FALSE, cancelled = FALSE;
    gsize outstanding = 0;
    gint64 write_due = 0;
    const gint64 write_timeout = MAX((gint64)WRITE_TIMEOUT_US, (gint64)job->options.timeout_ms * 2000);
    const gint64 expires = g_get_monotonic_time() + G_TIME_SPAN_DAY;
    if (!prepare(job, &temporary, &error)) goto finished;
    if (!tio_xmodem_init(&engine, &job->options, read_file, write_file, job,
            (uint64_t)(g_get_monotonic_time() / 1000))) {
        error = g_strdup("XMODEM engine rejected transfer options"); goto finished;
    }
    for (;;) {
        gint64 now = g_get_monotonic_time();
        g_mutex_lock(&job->mutex);
        gboolean abort = job->abort, cancel = job->cancel;
        gsize confirmed = job->confirmed; job->confirmed = 0;
        if (!input && !waiting) {
            input = g_queue_pop_head(&job->rx);
            if (input) job->queued -= g_bytes_get_size(input->bytes);
        }
        job->bytes = engine.transferred; job->blocks = engine.blocks;
        g_mutex_unlock(&job->mutex);
        if (abort) { error = g_strdup("XMODEM stopped: connection ended or input queue limit exceeded"); break; }
        if (confirmed) {
            if (!waiting || confirmed > outstanding) { error = g_strdup("XMODEM unexpected TX confirmation"); break; }
            tio_xmodem_consume(&engine, confirmed); outstanding -= confirmed;
            if (!outstanding) waiting = FALSE;
        }
        if (waiting && now >= write_due) { error = g_strdup("XMODEM serial write timed out"); break; }
        /* Never replace an in-flight frame with CAN: confirmed TX must still
         * refer to the exact engine output that was submitted to native I/O. */
        if ((cancel || now >= expires) && !cancelled && !waiting) { tio_xmodem_cancel(&engine); cancelled = TRUE; }
        size_t size = 0;
        const uint8_t *output = tio_xmodem_output(&engine, &size);
        if (!waiting && size) {
            g_mutex_lock(&job->mutex);
            job->out = g_bytes_new(output, size);
            g_mutex_unlock(&job->mutex);
            outstanding = size; waiting = TRUE; write_due = now + write_timeout;
        }
        if (waiting) goto wait;
        if (engine.result != TIO_XMODEM_RUNNING) {
            success = engine.result == TIO_XMODEM_DONE;
            if (!success) error = g_strdup(now >= expires ? "XMODEM session timed out" :
                                           tio_xmodem_result_string(engine.result));
            break;
        }
        if (input) {
            gsize length; const guint8 *bytes = g_bytes_get_data(input->bytes, &length);
            guint budget = 4096;
            while (input->offset < length && budget--) {
                tio_xmodem_feed(&engine, bytes[input->offset++], (uint64_t)(input->stamp / 1000));
                (void)tio_xmodem_output(&engine, &size);
                if (size || engine.result != TIO_XMODEM_RUNNING) break;
            }
            if (input->offset == length) { input_free(input); input = NULL; }
            tio_xmodem_tick(&engine, (uint64_t)(now / 1000));
            continue;
        }
        tio_xmodem_tick(&engine, (uint64_t)(now / 1000));
wait:
        g_mutex_lock(&job->mutex);
        if (!job->abort && !job->confirmed && (waiting || g_queue_is_empty(&job->rx)))
            g_cond_wait_until(&job->wake, &job->mutex, g_get_monotonic_time() + 10000);
        g_mutex_unlock(&job->mutex);
    }
finished:
    if (input) input_free(input);
    if (job->file) {
        if (fclose(job->file)) {
            success = FALSE;
            if (!error) error = g_strdup("XMODEM file finalization failed");
        }
        job->file = NULL;
    }
    if (temporary) {
        g_mutex_lock(&job->mutex);
        gboolean interrupted = job->abort || job->cancel;
        g_mutex_unlock(&job->mutex);
        if (success && interrupted) { success = FALSE; g_free(error); error = g_strdup("XMODEM cancelled before saving receive file"); }
        if (success) {
            g_autoptr(GFile) source = g_file_new_for_path(temporary), target = g_file_new_for_path(job->path);
            g_autoptr(GError) move_error = NULL;
            /* Never overwrite a destination that appeared while receiving. */
            if (!g_file_move(source, target, G_FILE_COPY_NO_FALLBACK_FOR_MOVE, NULL, NULL, NULL, &move_error)) {
                success = FALSE;
                g_free(error); error = g_strdup_printf("%s; received file retained at %s", move_error->message, temporary);
            }
        } else if (g_unlink(temporary) && errno != ENOENT) {
            gchar *details = g_strdup_printf("%s; partial file remains at %s", error ? error : "XMODEM stopped", temporary);
            g_free(error); error = details;
        }
    }
    g_mutex_lock(&job->mutex);
    job->bytes = engine.transferred; job->blocks = engine.blocks;
    job->success = success; job->done = TRUE;
    job->message = g_strdup(error ? error : "XMODEM completed");
    g_clear_pointer(&job->out, g_bytes_unref);
    g_mutex_unlock(&job->mutex);
    win_xmodem_unref(job); return NULL;
}
WinXmodem *win_xmodem_new(const char *path, const TioXmodemOptions *options)
{
    WinXmodem *job = g_new0(WinXmodem, 1); job->refs = 2;
    job->path = g_strdup(path); job->options = *options;
    g_mutex_init(&job->mutex); g_cond_init(&job->wake);
    GThread *thread = g_thread_new("win-xmodem", worker, job); g_thread_unref(thread); return job;
}
void win_xmodem_rx(WinXmodem *job, GBytes *bytes, gint64 stamp)
{
    gsize size = g_bytes_get_size(bytes);
    g_mutex_lock(&job->mutex);
    if (!job->done && size <= RX_LIMIT - job->queued) {
        Input *input = g_new0(Input, 1); input->bytes = g_bytes_ref(bytes); input->stamp = MAX(stamp, 0);
        job->queued += size; g_queue_push_tail(&job->rx, input);
    } else if (!job->done) job->abort = TRUE;
    g_cond_signal(&job->wake); g_mutex_unlock(&job->mutex);
}
void win_xmodem_confirm(WinXmodem *job, gsize length)
{
    g_mutex_lock(&job->mutex); job->confirmed += length;
    g_cond_signal(&job->wake); g_mutex_unlock(&job->mutex);
}
GBytes *win_xmodem_output(WinXmodem *job)
{
    g_mutex_lock(&job->mutex); GBytes *bytes = job->out ? g_bytes_ref(job->out) : NULL;
    g_mutex_unlock(&job->mutex); return bytes;
}
void win_xmodem_submitted(WinXmodem *job)
{ g_mutex_lock(&job->mutex); g_clear_pointer(&job->out, g_bytes_unref); g_mutex_unlock(&job->mutex); }
void win_xmodem_cancel(WinXmodem *job)
{ g_mutex_lock(&job->mutex); job->cancel = TRUE; g_cond_signal(&job->wake); g_mutex_unlock(&job->mutex); }
void win_xmodem_abort(WinXmodem *job)
{ g_mutex_lock(&job->mutex); job->abort = TRUE; g_cond_signal(&job->wake); g_mutex_unlock(&job->mutex); }
gboolean win_xmodem_snapshot(WinXmodem *job, guint64 *bytes, guint64 *blocks, gboolean *success, gchar **message)
{
    g_mutex_lock(&job->mutex);
    *bytes = job->bytes; *blocks = job->blocks; *success = job->success;
    *message = g_strdup(job->message); gboolean done = job->done;
    g_mutex_unlock(&job->mutex); return done;
}
