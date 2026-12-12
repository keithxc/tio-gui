/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "log_io.h"
#include "app_catalog.h"
#include <glib/gstdio.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef G_OS_WIN32
#include <io.h>
#include <windows.h>
#define close _close
#define write _write
#else
#include <unistd.h>
#endif
#define LOG_QUEUE_LIMIT (4U * 1024U * 1024U)
struct _TioLogWriter {
    gint refs, fd;
    TioLogRotation *rotation;
    GMutex mutex;
    GCond ready;
    GByteArray *pending;
    gsize queued;
    guint64 overflow_bytes;
#ifdef TIO_LOG_WRITER_TEST
    TioLogWriteFunc write_func;
    gpointer write_context;
    gboolean fail_pipe_read;
#endif
    gboolean started, closing, failed, append;
#ifdef G_OS_WIN32
    DWORD volume, index_high, index_low;
#else
    dev_t device;
    ino_t inode;
#endif
};
static GMutex reservations_lock;
static GSList *reservations;
static gboolean same_file(TioLogWriter *a, TioLogWriter *b)
{
#ifdef G_OS_WIN32
    return a->volume == b->volume && a->index_high == b->index_high && a->index_low == b->index_low;
#else
    return a->device == b->device && a->inode == b->inode;
#endif
}
static void release_reservation(TioLogWriter *log)
{
    g_mutex_lock(&reservations_lock);
    reservations = g_slist_remove(reservations, log);
    g_mutex_unlock(&reservations_lock);
}
void tio_log_unref(TioLogWriter *log)
{
    if (!log || !g_atomic_int_dec_and_test(&log->refs)) return;
    if (!log->started) release_reservation(log);
    if (log->fd >= 0) close(log->fd);
    tio_log_rotation_free(log->rotation);
    g_byte_array_unref(log->pending);
    g_mutex_clear(&log->mutex); g_cond_clear(&log->ready); g_free(log);
}
TioLogWriter *tio_log_open(const char *path, GError **error)
{
    if (!path || !*path) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Choose a log file first"); return NULL;
    }
    TioLogWriter *log = g_new0(TioLogWriter, 1); log->refs = 1; log->fd = -1;
    g_mutex_init(&log->mutex); g_cond_init(&log->ready);
    log->pending = g_byte_array_new();
#ifdef G_OS_WIN32
    log->fd = g_open(path, O_WRONLY | O_CREAT | O_APPEND | O_BINARY | O_NOINHERIT, 0600);
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE handle = log->fd < 0 ? INVALID_HANDLE_VALUE : (HANDLE)_get_osfhandle(log->fd);
    gboolean regular = handle != INVALID_HANDLE_VALUE && GetFileType(handle) == FILE_TYPE_DISK &&
        GetFileInformationByHandle(handle, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    if (regular) { log->volume = info.dwVolumeSerialNumber; log->index_high = info.nFileIndexHigh; log->index_low = info.nFileIndexLow; }
#else
    log->fd = g_open(path, O_WRONLY | O_CREAT | O_EXCL | O_APPEND | O_NONBLOCK | O_CLOEXEC, 0600);
    if (log->fd < 0 && errno == EEXIST) log->fd = g_open(path, O_WRONLY | O_APPEND | O_NONBLOCK | O_CLOEXEC, 0);
    struct stat info;
    gboolean regular = log->fd >= 0 && fstat(log->fd, &info) == 0 && S_ISREG(info.st_mode);
    if (regular) { log->device = info.st_dev; log->inode = info.st_ino; }
#endif
    if (!regular) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Could not open a regular log file");
        tio_log_unref(log); return NULL;
    }
    g_mutex_lock(&reservations_lock);
    gboolean busy = FALSE;
    for (GSList *p = reservations; p; p = p->next) if (same_file(log, p->data)) { busy = TRUE; break; }
    if (!busy) reservations = g_slist_prepend(reservations, log);
    g_mutex_unlock(&reservations_lock);
    if (busy) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, "Log file is already in use");
        tio_log_unref(log); return NULL;
    }
    return log;
}
TioLogWriter *tio_log_open_rotating(const char *path, const TioLogRotationPolicy *policy, GError **error)
{
    if (!tio_log_rotation_policy_valid(policy)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, TIO_CATALOG("Invalid log rotation policy")); return NULL;
    }
    if (!policy->max_bytes && !policy->interval_seconds) return tio_log_open(path, error);
    TioLogRotation *rotation = tio_log_rotation_new(path, policy, error);
    if (!rotation) return NULL;
    TioLogWriter *log = g_new0(TioLogWriter, 1);
    log->refs = 1; log->fd = -1; log->rotation = rotation;
    g_mutex_init(&log->mutex); g_cond_init(&log->ready);
    log->pending = g_byte_array_new(); return log;
}
#ifndef G_OS_WIN32
typedef struct { TioLogWriter *log; int fd; } LogPipe;
static gpointer read_log_pipe(gpointer data)
{
    LogPipe *pipe = data;
    guint8 buffer[65536];
    for (;;) {
        ssize_t count;
#ifdef TIO_LOG_WRITER_TEST
        if (pipe->log->fail_pipe_read) { errno = EIO; count = -1; }
        else
#endif
        count = read(pipe->fd, buffer, sizeof buffer);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            if (count < 0) { g_mutex_lock(&pipe->log->mutex); pipe->log->failed = TRUE; g_mutex_unlock(&pipe->log->mutex); }
            break;
        }
        g_mutex_lock(&pipe->log->mutex);
        while (!pipe->log->failed && !pipe->log->closing &&
               (gsize)count > LOG_QUEUE_LIMIT - pipe->log->queued)
            g_cond_wait(&pipe->log->ready, &pipe->log->mutex);
        gboolean ok = !pipe->log->failed && !pipe->log->closing;
        if (ok) {
            pipe->log->queued += (gsize)count;
            g_byte_array_append(pipe->log->pending, buffer, (guint)count);
            g_cond_broadcast(&pipe->log->ready);
        }
        g_mutex_unlock(&pipe->log->mutex);
        if (!ok) break;
    }
    close(pipe->fd); tio_log_close(pipe->log); tio_log_unref(pipe->log); g_free(pipe); return NULL;
}
static int rotating_pipe(TioLogWriter *log, GAsyncReadyCallback done, gpointer data, GError **error)
{
    int fds[2];
    if (pipe(fds)) {
        int saved = errno;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved), TIO_CATALOG("Could not create log pipe: %s"), g_strerror(saved)); return -1;
    }
    if (fcntl(fds[0], F_SETFD, FD_CLOEXEC) < 0 || fcntl(fds[1], F_SETFD, FD_CLOEXEC) < 0) {
        int saved = errno; close(fds[0]); close(fds[1]);
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved), TIO_CATALOG("Could not protect log pipe: %s"), g_strerror(saved)); return -1;
    }
    tio_log_start(log, TRUE, done, data);
    LogPipe *reader = g_new0(LogPipe, 1); reader->log = log; reader->fd = fds[0];
    g_atomic_int_inc(&log->refs);
    g_thread_unref(g_thread_new("log-pipe", read_log_pipe, reader)); return fds[1];
}
#endif
#ifndef G_OS_WIN32
int tio_log_dup_fd_async(TioLogWriter *log, GAsyncReadyCallback done, gpointer data, GError **error)
{
    g_return_val_if_fail(log && log->rotation && !log->started && !log->closing, -1);
    return rotating_pipe(log, done, data, error);
}
int tio_log_dup_fd(TioLogWriter *log, GError **error)
{
    g_return_val_if_fail(log != NULL, -1);
    if (log->rotation) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, TIO_CATALOG("Rotating child logs require asynchronous completion")); return -1;
    }
    g_mutex_lock(&log->mutex);
    int fd = -1, saved_errno = EBUSY;
    if (!log->started && !log->closing) {
        do { fd = fcntl(log->fd, F_DUPFD_CLOEXEC, 3); } while (fd < 0 && errno == EINTR);
        saved_errno = errno;
    }
    g_mutex_unlock(&log->mutex);
    if (fd < 0) g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved_errno),
                          "Could not duplicate the reserved log file: %s", g_strerror(saved_errno));
    return fd;
}
#endif
#ifdef TIO_LOG_WRITER_TEST
#ifndef G_OS_WIN32
void tio_log_test_fail_pipe_read(TioLogWriter *log)
{
    g_return_if_fail(log && !log->started); log->fail_pipe_read = TRUE;
}
#endif
void tio_log_test_set_write_func(TioLogWriter *log, TioLogWriteFunc write_func, gpointer context)
{
    g_return_if_fail(!log->started);
    log->write_func = write_func;
    log->write_context = context;
}
#endif

static gssize write_chunk(TioLogWriter *log, const guint8 *bytes, gsize length)
{
#ifdef TIO_LOG_WRITER_TEST
    if (log->write_func)
        return log->write_func(log->fd, bytes, length, log->write_context);
#endif
    /* Each batch fits the 4 MiB limit and the UCRT _write byte count. */
    return write(log->fd, bytes, (guint)length);
}

static void fail(TioLogWriter *log)
{
    g_mutex_lock(&log->mutex); log->failed = TRUE; g_cond_broadcast(&log->ready); g_mutex_unlock(&log->mutex);
}
static void writer(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source; (void)cancel; TioLogWriter *log = data;
    gboolean write_failed;
#ifdef G_OS_WIN32
    write_failed = !log->rotation && !log->append && _chsize_s(log->fd, 0) != 0;
#else
    write_failed = !log->rotation && !log->append && ftruncate(log->fd, 0) != 0;
#endif
    if (write_failed) fail(log);
    for (;;) {
        g_mutex_lock(&log->mutex);
        while (log->pending->len == 0 && !log->closing) g_cond_wait(&log->ready, &log->mutex);
        if (log->pending->len == 0) { g_mutex_unlock(&log->mutex); break; }
        GBytes *bytes = g_byte_array_free_to_bytes(log->pending);
        log->pending = g_byte_array_new();
        g_mutex_unlock(&log->mutex);
        gsize length; const guint8 *buffer = g_bytes_get_data(bytes, &length);
        gsize offset = 0;
        /* Queue overflow rejects future input, but accepted bytes still drain.
         * Only an actual file I/O failure prevents writing an accepted batch. */
        while (!write_failed && offset < length) {
            gsize available = length - offset;
            int fd = log->fd;
            if (log->rotation && !tio_log_rotation_prepare(log->rotation, available, &fd, &available, NULL)) {
                fail(log); write_failed = TRUE; break;
            }
            /* The rotation object owns its fd; borrow it only for this write. */
            log->fd = fd;
            gssize count = write_chunk(log, buffer + offset, available);
            if (log->rotation) log->fd = -1;
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) { fail(log); write_failed = TRUE; }
            else {
                offset += (gsize)count;
                if (log->rotation && !tio_log_rotation_written(log->rotation, (gsize)count, NULL)) { fail(log); write_failed = TRUE; }
            }
        }
        g_mutex_lock(&log->mutex); log->queued -= length; g_cond_broadcast(&log->ready); g_mutex_unlock(&log->mutex);
        g_bytes_unref(bytes);
    }
    /* Accepted bytes drain before close unless file I/O itself fails. */
    if (log->rotation ? !tio_log_rotation_close(log->rotation, NULL) : close(log->fd) != 0) {
        fail(log);
        write_failed = TRUE;
    }
    log->fd = -1;
    /* A close acknowledgement also makes this file available for a new tab,
     * even when the callback or another owner still holds the old writer. */
    release_reservation(log);
    guint64 dropped = tio_log_overflow_bytes(log);
    if (write_failed || (tio_log_failed(log) && !dropped))
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, TIO_CATALOG("Could not finish writing the log"));
    else if (dropped)
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK,
                                "Log queue full. Dropped %" G_GUINT64_FORMAT " log bytes.", dropped);
    else g_task_return_boolean(task, TRUE);
}
static gpointer writer_thread(gpointer data)
{
    GTask *task = data;
    writer(task, NULL, g_task_get_task_data(task), NULL);
    g_object_unref(task); return NULL;
}
void tio_log_start(TioLogWriter *log, gboolean append, GAsyncReadyCallback done, gpointer data)
{
    g_return_if_fail(log != NULL);
    g_mutex_lock(&log->mutex);
    if (log->started || log->closing) { g_mutex_unlock(&log->mutex); g_return_if_reached(); }
    log->started = TRUE; log->append = append;
    g_mutex_unlock(&log->mutex);
    GTask *task = g_task_new(NULL, NULL, done, data);
    g_atomic_int_inc(&log->refs); g_task_set_task_data(task, log, (GDestroyNotify)tio_log_unref);
    g_thread_unref(g_thread_new("session-log", writer_thread, task));
}
gboolean tio_log_finish(GAsyncResult *result, GError **error) { return g_task_propagate_boolean(G_TASK(result), error); }
gboolean tio_log_failed(TioLogWriter *log)
{
    if (!log) return FALSE;
    g_mutex_lock(&log->mutex); gboolean failed = log->failed; g_mutex_unlock(&log->mutex); return failed;
}
guint64 tio_log_overflow_bytes(TioLogWriter *log)
{
    g_mutex_lock(&log->mutex);
    guint64 bytes = log->overflow_bytes;
    g_mutex_unlock(&log->mutex);
    return bytes;
}
gboolean tio_log_enqueue(TioLogWriter *log, GBytes *bytes)
{
    gsize length = g_bytes_get_size(bytes);
    g_mutex_lock(&log->mutex);
    gboolean ok = log->started && !log->closing && !log->failed;
    if (ok && length > LOG_QUEUE_LIMIT - log->queued) {
        log->failed = TRUE;
        log->overflow_bytes = length;
        ok = FALSE;
    } else if (log->overflow_bytes && !log->closing) {
        log->overflow_bytes += MIN((guint64)length, G_MAXUINT64 - log->overflow_bytes);
    }
    /* Coalesce small inputs: the budget covers pending and in-flight payload,
     * without an unbounded per-input queue or retaining oversized backing data. */
    if (ok && length) {
        log->queued += length;
        g_byte_array_append(log->pending, g_bytes_get_data(bytes, NULL), (guint)length);
        g_cond_broadcast(&log->ready);
    }
    g_mutex_unlock(&log->mutex); return ok;
}
void tio_log_close(TioLogWriter *log)
{
    if (!log) return;
    g_mutex_lock(&log->mutex); log->closing = TRUE; g_cond_broadcast(&log->ready); g_mutex_unlock(&log->mutex);
}
