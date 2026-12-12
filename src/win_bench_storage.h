/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "capture_retention.h"

G_BEGIN_DECLS

/* Windows keeps all capture parts. Each part uses one exclusive create;
 * the caller owns the stream and the allocated pathname. */
GOutputStream *tio_win_capture_open_part(TioCaptureRetention *retention,
                                        guint serial, gchar **path, GError **error);

/* Constant-time accounting across parts. The writer admits one asynchronous
 * write at a time and reserves space for its final integrity record. */
gboolean tio_win_capture_has_space(TioCaptureRetention *retention,
                                   gsize length, guint64 limit, GError **error);

G_END_DECLS
