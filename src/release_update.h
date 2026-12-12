/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define TIO_RELEASE_API "https://api.github.com/repos/keithxc/tio-gui/releases/latest"
#define TIO_RELEASE_LATEST "https://github.com/keithxc/tio-gui/releases/latest"
#define TIO_RELEASE_TAG_PREFIX "https://github.com/keithxc/tio-gui/releases/tag/"

typedef enum {
    TIO_RELEASE_OPTIONAL,
    TIO_RELEASE_RECOMMENDED,
    TIO_RELEASE_CRITICAL
} TioReleaseLevel;

typedef struct {
    gchar *tag, *url, *published;
    TioReleaseLevel level;
    gchar *name, *body, *notice, *summary;
    GHashTable *notices; /* Canonical locale keys: en, zh_CN, zh_TW, ja, ko, de. */
} TioRelease;

typedef struct {
    TioRelease release;
    gchar *etag, *ignored_tag;
    gint64 last_check_unix;
    gboolean auto_check_updates;
    gchar *settings_path; /* Optional serial.ini/config.ini override; cache is its sibling. */
} TioUpdateCache;

/* Initialize releases to {0}. On failure parse leaves out unchanged. Only stable,
 * typed draft=false/prerelease=false GitHub objects are accepted, up to 1 MiB.
 * Body metadata: <!-- tio-gui-update\nlevel: critical\nnotice.zh-TW: ...\n-->
 * or <!-- tio-gui-update: level=recommended; notice=... -->. Separate comments
 * tio-gui-update-level: / tio-gui-update-notice[-locale]: are also supported. */
gboolean tio_release_parse(const gchar *json, gssize length, TioRelease *out, GError **error);
void tio_release_clear(TioRelease *release);
gboolean tio_release_newer(const TioRelease *release, const gchar *current);
const gchar *tio_release_notice(const TioRelease *release, const gchar *locale);
const gchar *tio_release_safe_url(const TioRelease *release);

/* Critical updates cannot be ignored, including an older persisted ignore. */
gboolean tio_update_ignored(const TioUpdateCache *cache);
gboolean tio_update_ignore(TioUpdateCache *cache);
void tio_update_restore(TioUpdateCache *cache);
void tio_update_cache_init(TioUpdateCache *cache);
void tio_update_cache_clear(TioUpdateCache *cache);
/* load expects initialized cache, resets invalid/missing data to defaults and
 * preserves settings_path. No serial settings files are read or written. */
void tio_update_cache_load(TioUpdateCache *cache);
gboolean tio_update_cache_save(const TioUpdateCache *cache, GError **error);
void tio_update_cache_set_settings_path(TioUpdateCache *cache, const gchar *path);
/* Newly allocated path; settings_path wins over TIO_GUI_SETTINGS_PATH, otherwise
 * g_get_user_config_dir()/tio-gui/update-cache.json (honors XDG_CONFIG_HOME). */
gchar *tio_update_cache_path(const TioUpdateCache *cache);

/* Internal helpers shared by the GTK-free implementation units. */
void tio_release_parse_metadata(TioRelease *release);
const gchar *tio_release_locale_key(const gchar *locale);
gboolean tio_release_tag_valid(const gchar *tag);

G_END_DECLS
