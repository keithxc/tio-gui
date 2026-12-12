/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_i18n.h"
#include <string.h>
#include "native_catalog.h"

static const char *const language_ids[] = {"zh_CN", "en", "zh_TW", "ja", "de", "ko"};
static const char *const language_names[] = {"简体中文", "English", "繁體中文", "日本語", "Deutsch", "한국어", NULL};
static const NativeCatalogLanguage *selected = &native_catalog_languages[0];

const char *const *native_language_names(void) { return language_names; }
const char *native_language_id(guint index)
{
    return index < G_N_ELEMENTS(language_ids) ? language_ids[index] : NULL;
}
guint native_language_index(const char *language)
{
    for (guint i = 0; i < G_N_ELEMENTS(language_ids); i++)
        if (!g_strcmp0(language, language_ids[i])) return i;
    return 0;
}
const char *native_language_normalize(const char *language)
{
    return language_ids[native_language_index(language)];
}
gboolean native_set_language(const char *language)
{
    if (g_strcmp0(language, "en") == 0) { g_atomic_pointer_set(&selected, NULL); return TRUE; }
    for (gsize i = 0; i < G_N_ELEMENTS(native_catalog_languages); i++) {
        if (!g_strcmp0(language, native_catalog_languages[i].language)) {
            g_atomic_pointer_set(&selected, &native_catalog_languages[i]);
            return TRUE;
        }
    }
    g_atomic_pointer_set(&selected, NULL);
    return FALSE;
}

static gboolean matches_source(const char *id, const char *value)
{
    if (!strcmp(id, value)) return TRUE;
    for (gsize l = 0; l < G_N_ELEMENTS(native_catalog_languages); l++) {
        const NativeCatalogLanguage *catalog = &native_catalog_languages[l];
        for (gsize i = 0; i < catalog->count; i++)
            if (!strcmp(id, catalog->entries[i].id) && !strcmp(value, catalog->entries[i].value)) return TRUE;
    }
    return FALSE;
}

const char *native_retranslate(const char **source_id, const char *value)
{
    if (!source_id || !value) return value;
    if (*source_id && matches_source(*source_id, value)) return native_translate(*source_id);
    *source_id = NULL;
    /* Prefer exact source IDs, then accept only unambiguous translated text. */
    const char *found = NULL;
    for (gsize l = 0; l < G_N_ELEMENTS(native_catalog_languages); l++) {
        const NativeCatalogLanguage *catalog = &native_catalog_languages[l];
        for (gsize i = 0; i < catalog->count; i++)
            if (!strcmp(value, catalog->entries[i].id)) {
                *source_id = catalog->entries[i].id;
                return native_translate(*source_id);
            }
    }
    for (gsize l = 0; l < G_N_ELEMENTS(native_catalog_languages); l++) {
        const NativeCatalogLanguage *catalog = &native_catalog_languages[l];
        for (gsize i = 0; i < catalog->count; i++) {
            if (strcmp(value, catalog->entries[i].value)) continue;
            if (found && strcmp(found, catalog->entries[i].id)) return value;
            found = catalog->entries[i].id;
        }
    }
    *source_id = found;
    return found ? native_translate(found) : value;
}

const char *native_translate(const char *id)
{
    const NativeCatalogLanguage *catalog = g_atomic_pointer_get(&selected);
    if (!id || !catalog) return id;
    gsize low = 0, high = catalog->count;
    while (low < high) {
        gsize mid = low + (high - low) / 2;
        int order = strcmp(id, catalog->entries[mid].id);
        if (!order) return catalog->entries[mid].value;
        if (order < 0) high = mid; else low = mid + 1;
    }
    /* gettext() on a plural msgid returns its first translated form. */
    for (gsize i = 0; i < catalog->plural_count; i++)
        if (!strcmp(id, catalog->plurals[i].id)) return catalog->plurals[i].forms[0];
    return id;
}

const char *native_ntranslate(const char *id, const char *plural, gulong count)
{
    const NativeCatalogLanguage *catalog = g_atomic_pointer_get(&selected);
    if (id && catalog) {
        for (gsize i = 0; i < catalog->plural_count; i++) {
            if (!strcmp(id, catalog->plurals[i].id)) {
                guint form = catalog->forms == 1 ? 0 : count != 1;
                return catalog->plurals[i].forms[form];
            }
        }
    }
    return count == 1 ? id : plural;
}

const char *native_ptranslate(const char *context, const char *id)
{
    if (!context || !id) return native_translate(id);
    g_autofree char *key = g_strconcat(context, "\004", id, NULL);
    const char *value = native_translate(key);
    return value == key ? id : value;
}
