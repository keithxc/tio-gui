/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gio/gio.h>
#include "log_rotation.h"

typedef struct _TioLogWriter TioLogWriter;
/* Open without truncation; reserve the regular file's identity process-wide.
 * Unstarted reservations must be released. Started writers own their reservation
 * until their asynchronous close has completed, even after the UI releases it. */
TioLogWriter *tio_log_open(const char *path, GError **error);
TioLogWriter *tio_log_open_rotating(const char *path, const TioLogRotationPolicy *policy, GError **error);
#ifndef G_OS_WIN32
/* Duplicate an unstarted reservation without reopening its path or changing
 * its contents. Caller owns the CLOEXEC descriptor; retain the reservation
 * until the child using it exits. Suitable for VTE's owned fd handoff. */
int tio_log_dup_fd(TioLogWriter *log, GError **error);
/* Rotating child-pipe logging: callback acknowledges EOF, drain and close. */
int tio_log_dup_fd_async(TioLogWriter *log, GAsyncReadyCallback done, gpointer data, GError **error);
#endif
void tio_log_start(TioLogWriter *log, gboolean append, GAsyncReadyCallback done, gpointer data);
/* WOULD_BLOCK means only overflow. A disk failure takes precedence even
 * when overflow was already latched and the accepted data was draining. */
gboolean tio_log_finish(GAsyncResult *result, GError **error);
/* Bounded pending + in-flight bytes. Overflow rejects further input, but close
 * still drains accepted bytes and finish reports the failure. */
gboolean tio_log_enqueue(TioLogWriter *log, GBytes *bytes);
gboolean tio_log_failed(TioLogWriter *log);
/* Bytes rejected after reaching the queue limit. Includes later enqueue
 * attempts while the serial backend drains its confirmed receive events. */
guint64 tio_log_overflow_bytes(TioLogWriter *log);
#ifdef TIO_LOG_WRITER_TEST
typedef gssize (*TioLogWriteFunc)(int fd, const guint8 *data, gsize length, gpointer context);
void tio_log_test_set_write_func(TioLogWriter *log, TioLogWriteFunc write_func, gpointer context);
#ifndef G_OS_WIN32
/* Deterministically inject a hard error in the child-pipe read worker. */
void tio_log_test_fail_pipe_read(TioLogWriter *log);
#endif
#endif
void tio_log_close(TioLogWriter *log);
void tio_log_unref(TioLogWriter *log);
