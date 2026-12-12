/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gio/gio.h>
typedef struct {
    guint64 max_bytes; /* 0 disables size rotation */
    guint interval_seconds; /* 0, 3600 or 86400; elapsed monotonic time */
    guint keep_files; /* 0 unlimited; includes the active part */
} TioLogRotationPolicy;
typedef struct _TioLogRotation TioLogRotation;
gboolean tio_log_rotation_policy_valid(const TioLogRotationPolicy *policy);
/* Policy with both thresholds off uses the legacy writer. Retention alone
 * never enables rotation. Paths are siblings of the chosen path. */
TioLogRotation *tio_log_rotation_new(const char *path, const TioLogRotationPolicy *policy, GError **error);
void tio_log_rotation_free(TioLogRotation *rotation);
gboolean tio_log_rotation_close(TioLogRotation *rotation, GError **error);
/* Prepare the next exact-size slice, rotating only when there are bytes to
 * write. This prevents empty parts after idle time or exact-boundary close. */
gboolean tio_log_rotation_prepare(TioLogRotation *rotation, gsize requested,
                                  int *fd, gsize *available, GError **error);
gboolean tio_log_rotation_written(TioLogRotation *rotation, gsize bytes, GError **error);
#ifdef TIO_LOG_WRITER_TEST
void tio_log_rotation_test_clock(TioLogRotation *rotation, gint64 monotonic_us);
void tio_log_rotation_test_next_name(TioLogRotation *rotation, const char *basename);
#endif
