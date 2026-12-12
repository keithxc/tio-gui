/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gio/gio.h>

typedef struct _TioCaptureRetention TioCaptureRetention;

/* Pins the selected parent directory. POSIX only; no pathname-based fallback.
 * A private hidden directory holds identity anchors without one fd per part.
 * Filesystems without hard links use a bounded fd per retained part instead;
 * the 1001-part limit and OS fd limit report explicit errors on exhaustion.
 * Its empty directory is cleaned in private/sticky owned parents. In a shared
 * non-sticky parent it is retained: deleting its public name can race with
 * another writer replacing that name. */
TioCaptureRetention *tio_capture_retention_new(const char *base_path, GError **error);
void tio_capture_retention_free(TioCaptureRetention *retention);
/* FALSE means the filesystem cannot protect private deletion staging. Parts
 * are still created/rotated, but pruning becomes a bounded-memory no-op. */
gboolean tio_capture_retention_automatic(const TioCaptureRetention *retention);

/* Exclusively creates base / base.partNNNN relative to the pinned parent.
 * The caller owns the returned fd and path. The fd can be wrapped in a
 * GUnixOutputStream with close_fd=TRUE. No pre-existing part is overwritten. */
gboolean tio_capture_retention_create(TioCaptureRetention *retention, guint serial,
                                     int *fd, gchar **path, GError **error);

/* Call only after a successful complete write. Header writes use FALSE;
 * complete event writes use TRUE. Do not call after a failed/partial write. */
void tio_capture_retention_written(TioCaptureRetention *retention, gsize bytes,
                                  gboolean complete_event);

/* Call only after successful writes. Does nothing until the latest part has
 * its header and one complete event. Keeps at least the newest part. A changed
 * or missing old name is an error: it never deletes a replacement or guesses
 * where a renamed file went. A failed safe restore leaves the displaced entry
 * in the private directory, and reports that path in the error. */
gboolean tio_capture_retention_prune(TioCaptureRetention *retention, guint keep_files,
                                    guint64 disk_limit, GError **error);

#ifndef G_OS_WIN32
/* Shared receive-log rotation: names must be single basenames. Forget drops
 * identity anchors without deleting public files (unlimited retention). */
gboolean tio_capture_retention_create_named(TioCaptureRetention *retention, const char *name,
                                           int *fd, gchar **path, GError **error);
void tio_capture_retention_forget(TioCaptureRetention *retention);
#endif
