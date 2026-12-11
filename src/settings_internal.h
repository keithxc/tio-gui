/* SPDX-License-Identifier: GPL-3.0-only */

#pragma once

#include "settings.h"

/* Shared INI group names used by conversion and store validation. */
#define TIO_GUI_PROFILE_PREFIX "profile:"
#define TIO_GUI_TAB_PREFIX "tab:"

/* Private helpers shared only by the settings implementation modules. */
void tio_settings_replace_string(gchar **destination, const char *value);
void tio_settings_read_key_file(TioSettings *settings, GKeyFile *key_file);
gchar *tio_settings_serialize(const TioSettings *settings, gsize *length, GError **error);

#define TIO_SETTINGS_BYTES (8 * 1024 * 1024)
#define TIO_SETTINGS_TABS 64
#define TIO_SETTINGS_SEQUENCES 100
#define TIO_SETTINGS_PROFILES 128
gboolean tio_settings_check_key_file(GKeyFile *file, GError **error);
