/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gio/gio.h>

typedef struct _TioLogWriter TioLogWriter;
/* Open without truncation; reserve the regular file's identity process-wide.
 * Unstarted reservations must be released. Started writers own their reservation
 * until their asynchronous close has completed, even after the UI releases it. */
TioLogWriter *tio_log_open(const char *path, GError **error);
#ifndef G_OS_WIN32
/* Duplicate an unstarted reservation without reopening its path or changing
 * its contents. Caller owns the CLOEXEC descriptor; retain the reservation
 * until the child using it exits. Suitable for VTE's owned fd handoff. */
int tio_log_dup_fd(TioLogWriter *log, GError **error);
#endif
void tio_log_start(TioLogWriter *log, gboolean append, GAsyncReadyCallback done, gpointer data);
gboolean tio_log_finish(GAsyncResult *result, GError **error);
/* Bounded pending + in-flight bytes. Overflow rejects further input, but close
 * still drains accepted bytes and finish reports the failure. */
gboolean tio_log_enqueue(TioLogWriter *log, GBytes *bytes);
gboolean tio_log_failed(TioLogWriter *log);
void tio_log_close(TioLogWriter *log);
void tio_log_unref(TioLogWriter *log);
