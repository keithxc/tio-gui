/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>
/* UI-thread-only, as are the native console's language/retranslation callbacks.
 * Stable settings/menu order: Chinese default, legacy English index 1. */
const char *const *native_language_names(void);
const char *native_language_id(guint index);
guint native_language_index(const char *language);
const char *native_language_normalize(const char *language);
/* Retain the source ID per UI property. Never pass editable user content.
 * Unknown or ambiguous text is preserved; returned catalog IDs live forever. */
const char *native_retranslate(const char **source_id, const char *value);
/* Exact application locale IDs; unavailable locales select English and return FALSE.
 * Additional languages must be embedded with native-catalog.py --catalog LANG=MO. */
gboolean native_set_language(const char *language);
const char *native_translate(const char *id) G_GNUC_FORMAT(1);
const char *native_ntranslate(const char *id, const char *plural, gulong count);
const char *native_ptranslate(const char *context, const char *id) G_GNUC_FORMAT(2);
#undef _
#define _(id) native_translate(id)
