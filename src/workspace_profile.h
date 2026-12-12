/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "settings.h"

#define TIO_WORKSPACE_PROFILE_BYTES ((gsize)2 * 1024 * 1024)
/* schema_version:1. Only the documented portable allowlist is encoded.
 * Decode and prepare are transactional; output must be initialized. */
gchar *tio_workspace_profile_encode(const TioSettings *settings, GError **error);
gboolean tio_workspace_profile_decode(TioSettings *portable, const char *json,
                                      gsize length, GError **error);
gboolean tio_workspace_profile_prepare(TioSettings *candidate, const TioSettings *current,
    const TioSettings *incoming, gboolean replace, gchar **summary, GError **error);

/* Deep copy through the validated persisted settings schema. */
gboolean tio_workspace_profile_copy(TioSettings *destination, const TioSettings *source, GError **error);
