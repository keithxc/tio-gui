/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "log_rotation.h"
#include "app_catalog.h"
#include "capture_retention.h"
#include <errno.h>
#include <string.h>
#include <fcntl.h>
#ifdef G_OS_WIN32
#include <io.h>
#include <windows.h>
#define close _close
#else
#include <unistd.h>
#endif
struct _TioLogRotation {
    TioLogRotationPolicy policy;
    gchar *directory, *prefix;
    guint serial;
    int fd;
    guint64 bytes;
    gint64 opened;
#ifdef TIO_LOG_WRITER_TEST
    gint64 test_now;
    gchar *test_next_name;
#endif
#ifdef G_OS_WIN32
    GQueue retained; /* DELETE-capable identity handles, never pathname deletion */
#else
    TioCaptureRetention *retention;
#endif
};
static gint64 now(TioLogRotation *rotation)
{
#ifdef TIO_LOG_WRITER_TEST
    if (rotation->test_now >= 0) return rotation->test_now;
#else
    (void)rotation;
#endif
    return g_get_monotonic_time();
}
gboolean tio_log_rotation_policy_valid(const TioLogRotationPolicy *policy)
{
    if (!policy) return FALSE;
    guint64 mb = policy->max_bytes / (1024U * 1024U);
    return policy->max_bytes == mb * (1024U * 1024U) &&
        (mb == 0 || mb == 1 || mb == 5 || mb == 10 || mb == 50) &&
        (policy->interval_seconds == 0 || policy->interval_seconds == 3600 || policy->interval_seconds == 86400) &&
        policy->keep_files <= 1000;
}
static void io_error(GError **error, const char *message)
{
    int saved = errno;
    g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved), "%s: %s", TIO_CATALOG(message), g_strerror(saved));
}
static gboolean open_part(TioLogRotation *rotation, GError **error)
{
    if (rotation->serial == G_MAXUINT) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, TIO_CATALOG("Log part number exhausted")); return FALSE;
    }
    g_autoptr(GDateTime) date = g_date_time_new_now_utc();
    g_autofree gchar *stamp = g_date_time_format(date, "%Y%m%d-%H%M%S");
    g_autofree gchar *name = g_strdup_printf("%s-%s-part%03u.log", rotation->prefix, stamp, ++rotation->serial);
#ifdef TIO_LOG_WRITER_TEST
    if (rotation->test_next_name) { g_free(name); name = g_steal_pointer(&rotation->test_next_name); }
#endif
#ifdef G_OS_WIN32
    g_autofree gchar *path = g_build_filename(rotation->directory, name, NULL);
    g_autofree gunichar2 *wide = g_utf8_to_utf16(path, -1, NULL, NULL, error);
    if (!wide) return FALSE;
    HANDLE file = CreateFileW((LPCWSTR)wide, GENERIC_WRITE | DELETE, FILE_SHARE_READ, NULL,
                             CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        DWORD code = GetLastError();
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, TIO_CATALOG("Could not exclusively create log part (Windows error %lu)"), code); return FALSE;
    }
    HANDLE anchor = INVALID_HANDLE_VALUE;
    if (rotation->policy.keep_files && !DuplicateHandle(GetCurrentProcess(), file, GetCurrentProcess(),
            &anchor, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
        CloseHandle(file); g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, TIO_CATALOG("Could not pin log identity")); return FALSE;
    }
    rotation->fd = _open_osfhandle((intptr_t)file, O_WRONLY | O_BINARY | O_NOINHERIT);
    if (rotation->fd < 0) { CloseHandle(file); if (anchor != INVALID_HANDLE_VALUE) CloseHandle(anchor); io_error(error, "Could not open log descriptor"); return FALSE; }
    if (anchor != INVALID_HANDLE_VALUE) g_queue_push_tail(&rotation->retained, anchor);
#else
    g_autofree gchar *path = NULL;
    if (!rotation->policy.keep_files) tio_capture_retention_forget(rotation->retention);
    if (!tio_capture_retention_create_named(rotation->retention, name, &rotation->fd, &path, error)) return FALSE;
#endif
    rotation->bytes = 0; rotation->opened = now(rotation);
    return TRUE;
}
TioLogRotation *tio_log_rotation_new(const char *path, const TioLogRotationPolicy *policy, GError **error)
{
    if (!path || !*path || !tio_log_rotation_policy_valid(policy) || (!policy->max_bytes && !policy->interval_seconds)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, TIO_CATALOG("Invalid log rotation policy or path")); return NULL;
    }
    g_autofree gchar *base = g_path_get_basename(path);
    if (!strcmp(base, ".") || !strcmp(base, "..") || !strcmp(base, G_DIR_SEPARATOR_S)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, TIO_CATALOG("Invalid log basename")); return NULL;
    }
    TioLogRotation *rotation = g_new0(TioLogRotation, 1);
    rotation->fd = -1; rotation->policy = *policy;
#ifdef TIO_LOG_WRITER_TEST
    rotation->test_now = -1;
#endif
    rotation->directory = g_path_get_dirname(path);
    if (g_str_has_suffix(base, ".log")) base[strlen(base) - 4] = '\0';
    g_autofree gchar *uuid = g_uuid_string_random();
    rotation->prefix = g_strdup_printf("%s-%s", *base ? base : "serial", uuid);
#ifndef G_OS_WIN32
    rotation->retention = tio_capture_retention_new(path, error);
    if (!rotation->retention) goto failure;
    if (policy->keep_files && !tio_capture_retention_automatic(rotation->retention)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, TIO_CATALOG("This directory cannot safely retain a limited number of log files")); goto failure;
    }
#endif
    if (!open_part(rotation, error)) goto failure;
    return rotation;
failure:
    tio_log_rotation_free(rotation); return NULL;
}
gboolean tio_log_rotation_close(TioLogRotation *rotation, GError **error)
{
    if (rotation->fd < 0) return TRUE;
    int fd = rotation->fd; rotation->fd = -1;
    if (!close(fd)) return TRUE;
    io_error(error, "Could not close log part"); return FALSE;
}
void tio_log_rotation_free(TioLogRotation *rotation)
{
    if (!rotation) return;
    if (rotation->fd >= 0) close(rotation->fd);
#ifdef G_OS_WIN32
    while (!g_queue_is_empty(&rotation->retained)) CloseHandle(g_queue_pop_head(&rotation->retained));
#else
    tio_capture_retention_free(rotation->retention);
#endif
    #ifdef TIO_LOG_WRITER_TEST
    g_free(rotation->test_next_name);
#endif
    g_free(rotation->directory); g_free(rotation->prefix); g_free(rotation);
}
gboolean tio_log_rotation_prepare(TioLogRotation *rotation, gsize requested, int *fd, gsize *available, GError **error)
{
    if (rotation->fd < 0) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CLOSED, TIO_CATALOG("Rotating log is closed")); return FALSE;
    }
    gboolean due = rotation->policy.interval_seconds &&
        now(rotation) - rotation->opened >= (gint64)rotation->policy.interval_seconds * G_TIME_SPAN_SECOND;
    if (requested && rotation->bytes && (due || (rotation->policy.max_bytes && rotation->bytes >= rotation->policy.max_bytes))) {
        int old = rotation->fd; rotation->fd = -1;
        if (close(old)) { io_error(error, "Could not close log part"); return FALSE; }
        if (!open_part(rotation, error)) return FALSE;
    }
    *fd = rotation->fd; *available = requested;
    if (rotation->policy.max_bytes) *available = MIN((guint64)requested, rotation->policy.max_bytes - rotation->bytes);
    return TRUE;
}
gboolean tio_log_rotation_written(TioLogRotation *rotation, gsize bytes, GError **error)
{
    rotation->bytes += bytes;
    if (!bytes || !rotation->policy.keep_files) return TRUE;
#ifdef G_OS_WIN32
    while (g_queue_get_length(&rotation->retained) > rotation->policy.keep_files) {
        HANDLE old = g_queue_peek_head(&rotation->retained);
        FILE_DISPOSITION_INFO disposition = {TRUE};
        if (!SetFileInformationByHandle(old, FileDispositionInfo, &disposition, sizeof disposition)) {
            DWORD code = GetLastError();
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, TIO_CATALOG("Could not expire owned log part (Windows error %lu)"), code); return FALSE;
        }
        CloseHandle(g_queue_pop_head(&rotation->retained));
    }
    return TRUE;
#else
    tio_capture_retention_written(rotation->retention, 0, FALSE);
    tio_capture_retention_written(rotation->retention, bytes, TRUE);
    return tio_capture_retention_prune(rotation->retention, rotation->policy.keep_files, G_MAXUINT64, error);
#endif
}
#ifdef TIO_LOG_WRITER_TEST
void tio_log_rotation_test_next_name(TioLogRotation *rotation, const char *basename)
{
    g_free(rotation->test_next_name); rotation->test_next_name = g_strdup(basename);
}
void tio_log_rotation_test_clock(TioLogRotation *rotation, gint64 monotonic_us)
{
    if (rotation->test_now < 0) rotation->opened = monotonic_us;
    rotation->test_now = monotonic_us;
}
#endif
