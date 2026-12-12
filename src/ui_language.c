/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "ui_language.h"
#include <glib/gstdio.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <string.h>
#include <unistd.h>
#include "native_catalog.h"

typedef struct { gchar *text; const char *second; gboolean plural; } Message;
typedef struct {
    const NativeCatalogLanguage *embedded;
    GHashTable *messages;
    guint forms;
} Catalog;

/* Published catalogs are immutable and retained: a worker can keep a translated
 * format string while the UI switches language. No libc locale or environment
 * mutation participates in selection or lookup. */
static Catalog *selected;
static GMutex catalog_lock;
static GHashTable *catalogs;
static gchar *directory;
static gchar *system_language;

static const char *supported_language(const char *name)
{
    if (!name) return NULL;
    if (!g_ascii_strncasecmp(name, "zh_TW", 5) || !g_ascii_strncasecmp(name, "zh-Hant", 7)
        || !g_ascii_strncasecmp(name, "zh_HK", 5)) return "zh_TW";
    if (!g_ascii_strncasecmp(name, "zh", 2)) return "zh_CN";
    if (!g_ascii_strncasecmp(name, "ja", 2)) return "ja";
    if (!g_ascii_strncasecmp(name, "de", 2)) return "de";
    if (!g_ascii_strncasecmp(name, "ko", 2)) return "ko";
    if (!g_ascii_strncasecmp(name, "en", 2) || !strcmp(name, "C") || !strcmp(name, "POSIX")) return "en";
    return NULL;
}

static void initialize_locked(const char *locale_directory)
{
    if (catalogs) return;
    catalogs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    const char *const *names = g_get_language_names();
    for (guint i = 0; names[i] && !system_language; i++) {
        const char *language = supported_language(names[i]);
        if (language) system_language = g_strdup(language);
    }
    if (!system_language) system_language = g_strdup("en");
    if (!locale_directory || !*locale_directory) {
#if defined(TIO_GUI_BUILD_LOCALE_DIR) && defined(TIO_GUI_LOCALE_DIR)
        locale_directory = g_file_test(TIO_GUI_BUILD_LOCALE_DIR, G_FILE_TEST_IS_DIR)
            ? TIO_GUI_BUILD_LOCALE_DIR : TIO_GUI_LOCALE_DIR;
#endif
    }
    directory = g_strdup(locale_directory);
}

void ui_language_init(const char *locale_directory)
{
    g_mutex_lock(&catalog_lock);
    initialize_locked(locale_directory);
    g_mutex_unlock(&catalog_lock);
}

static guint32 word(const guint8 *data, gsize position, gboolean swapped)
{
    guint32 value;
    memcpy(&value, data + position, sizeof value);
    value = GUINT32_FROM_LE(value);
    return swapped ? GUINT32_SWAP_LE_BE(value) : value;
}

static gboolean region(gsize length, guint32 offset, guint32 size)
{
    return offset < length && size < length - offset;
}

static gboolean valid_strings(const char *text, guint32 length)
{
    gsize offset = 0;
    while (offset < length) {
        gsize size = strlen(text + offset);
        if (!g_utf8_validate(text + offset, (gssize)size, NULL)) return FALSE;
        offset += size + 1;
    }
    return TRUE;
}

static void message_free(gpointer data)
{
    Message *message = data;
    g_free(message->text);
    g_free(message);
}

static gchar *read_catalog(const char *path, gsize *length)
{
    int fd = g_open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);
    if (fd < 0) return NULL;
    struct stat status;
    const gsize limit = 16 * 1024 * 1024;
    if (fstat(fd, &status) || !S_ISREG(status.st_mode) || status.st_size < 28
        || (guint64)status.st_size > limit) { close(fd); return NULL; }
    /* One extra byte detects concurrent growth. Neither an oversized file nor
     * a special file can trigger an unbounded read/allocation before parsing. */
    gsize capacity = (gsize)status.st_size + 1, used = 0;
    gchar *contents = g_malloc(capacity);
    while (used < capacity) {
        ssize_t count = read(fd, contents + used, capacity - used);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) { g_free(contents); close(fd); return NULL; }
        if (!count) break;
        used += (gsize)count;
    }
    close(fd);
    if (used == capacity || used < 28) { g_free(contents); return NULL; }
    *length = used;
    return contents;
}

/* Read the documented GNU MO tables without invoking gettext's process-global
 * catalog selector. Only the plural rules in our shipped locales are accepted. */
static GHashTable *load_messages(const char *path, guint *forms)
{
    gsize length = 0;
    g_autofree gchar *contents = read_catalog(path, &length);
    if (!contents) return NULL;
    const guint8 *data = (const guint8 *)contents;
    guint32 magic = word(data, 0, FALSE);
    if (magic != 0x950412de && magic != 0xde120495) return NULL;
    gboolean swapped = magic == 0xde120495;
    guint32 count = word(data, 8, swapped), originals = word(data, 12, swapped), translations = word(data, 16, swapped);
    if (word(data, 4, swapped) > 1 || count > 100000 || originals > length || translations > length
        || (guint64)count * 8 > length - originals || (guint64)count * 8 > length - translations) return NULL;
    GHashTable *messages = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, message_free);
    guint plural_forms = 0;
    for (guint32 i = 0; i < count; i++) {
        guint32 ilen = word(data, originals + i * 8, swapped), ipos = word(data, originals + i * 8 + 4, swapped);
        guint32 vlen = word(data, translations + i * 8, swapped), vpos = word(data, translations + i * 8 + 4, swapped);
        if (!region(length, ipos, ilen) || !region(length, vpos, vlen) || data[ipos + ilen] || data[vpos + vlen]) goto invalid;
        const char *id = contents + ipos, *value = contents + vpos;
        if (!valid_strings(id, ilen) || !valid_strings(value, vlen)) goto invalid;
        gsize id_first = strlen(id), value_first = strlen(value);
        if ((id_first < ilen && strlen(id + id_first + 1) != ilen - id_first - 1)
            || (value_first < vlen && strlen(value + value_first + 1) != vlen - value_first - 1)) goto invalid;
        if (!ilen) {
            g_autofree gchar *compact = g_strdup(value);
            gchar *to = compact;
            for (const char *from = value; *from; from++) if (!g_ascii_isspace(*from)) *to++ = *from;
            *to = 0;
            if (strstr(compact, "Plural-Forms:nplurals=1;plural=0;")) plural_forms = 1;
            else if (strstr(compact, "Plural-Forms:nplurals=2;plural=(n!=1);")
                     || strstr(compact, "Plural-Forms:nplurals=2;plural=n!=1;")) plural_forms = 2;
            continue;
        }
        if (!vlen) continue;
        Message *message = g_new0(Message, 1);
        message->plural = id_first < ilen;
        message->text = g_memdup2(value, (gsize)vlen + 1);
        if (value_first < vlen) message->second = message->text + value_first + 1;
        g_hash_table_replace(messages, g_strdup(id), message);
    }
    if (!plural_forms) goto invalid;
    GHashTableIter iterator;
    gpointer item;
    g_hash_table_iter_init(&iterator, messages);
    while (g_hash_table_iter_next(&iterator, NULL, &item)) {
        Message *message = item;
        if (message->second && (!message->plural || plural_forms != 2)) goto invalid;
        if (message->plural && plural_forms == 2 && !message->second) goto invalid;
    }
    *forms = plural_forms;
    return messages;
invalid:
    g_hash_table_unref(messages);
    return NULL;
}

gboolean ui_language_select(const char *language)
{
    g_mutex_lock(&catalog_lock);
    initialize_locked(NULL);
    if (!language || !strcmp(language, "system")) language = system_language;
    const char *supported = supported_language(language);
    if (!supported || strcmp(supported, language)) { g_mutex_unlock(&catalog_lock); return FALSE; }
    if (!strcmp(language, "en")) {
        g_atomic_pointer_set(&selected, NULL);
        g_mutex_unlock(&catalog_lock);
        return TRUE;
    }
    Catalog *catalog = g_hash_table_lookup(catalogs, language);
    if (!catalog) {
        catalog = g_new0(Catalog, 1);
        for (gsize i = 0; i < G_N_ELEMENTS(native_catalog_languages); i++) {
            if (!strcmp(language, native_catalog_languages[i].language)) {
                catalog->embedded = &native_catalog_languages[i];
                break;
            }
        }
        if (directory) {
            g_autofree gchar *path = g_build_filename(directory, language, "LC_MESSAGES", "tio-gui.mo", NULL);
            catalog->messages = load_messages(path, &catalog->forms);
        }
        if (!catalog->embedded && !catalog->messages) { g_free(catalog); g_mutex_unlock(&catalog_lock); return FALSE; }
        g_hash_table_insert(catalogs, g_strdup(language), catalog);
    }
    g_atomic_pointer_set(&selected, catalog);
    g_mutex_unlock(&catalog_lock);
    return TRUE;
}

const char *ui_language_current(void)
{
    const char *language = "en";
    g_mutex_lock(&catalog_lock);
    Catalog *catalog = g_atomic_pointer_get(&selected);
    if (catalog && catalogs) {
        GHashTableIter iterator;
        gpointer key, value;
        g_hash_table_iter_init(&iterator, catalogs);
        while (g_hash_table_iter_next(&iterator, &key, &value)) {
            if (value == catalog) { language = key; break; }
        }
    }
    g_mutex_unlock(&catalog_lock);
    return language;
}

const char *ui_translate(const char *id)
{
    Catalog *catalog = g_atomic_pointer_get(&selected);
    if (!catalog || !id) return id;
    Message *message = catalog->messages ? g_hash_table_lookup(catalog->messages, id) : NULL;
    if (message) return message->text;
    const NativeCatalogLanguage *embedded = catalog->embedded;
    if (!embedded) return id;
    gsize low = 0, high = embedded->count;
    while (low < high) {
        gsize middle = low + (high - low) / 2;
        int order = strcmp(id, embedded->entries[middle].id);
        if (!order) return embedded->entries[middle].value;
        if (order < 0) high = middle; else low = middle + 1;
    }
    for (gsize i = 0; i < embedded->plural_count; i++)
        if (!strcmp(id, embedded->plurals[i].id)) return embedded->plurals[i].forms[0];
    return id;
}

const char *ui_ntranslate(const char *id, const char *plural, gulong count)
{
    Catalog *catalog = g_atomic_pointer_get(&selected);
    if (catalog && id) {
        Message *message = catalog->messages ? g_hash_table_lookup(catalog->messages, id) : NULL;
        if (message) return catalog->forms == 2 && count != 1 && message->second ? message->second : message->text;
        const NativeCatalogLanguage *embedded = catalog->embedded;
        if (embedded) for (gsize i = 0; i < embedded->plural_count; i++)
            if (!strcmp(id, embedded->plurals[i].id)) return embedded->plurals[i].forms[embedded->forms == 1 ? 0 : count != 1];
    }
    return count == 1 ? id : plural;
}
