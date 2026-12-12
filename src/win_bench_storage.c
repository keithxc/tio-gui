/* SPDX-License-Identifier: GPL-3.0-only */
#include "win_bench_storage.h"
#include <string.h>

/* This backend intentionally has constant memory use across rotations. It
 * never opens a descriptor, keeps historical paths, or deletes public names.
 */
struct _TioCaptureRetention {
    GFile *parent;
    gchar *base;
    guint64 bytes;
    gboolean have_part, accounting_failed;
};

static gboolean valid_retention(TioCaptureRetention *retention, GError **error)
{
    if (!retention) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "Windows capture storage is not initialized");
        return FALSE;
    }
    if (retention->accounting_failed) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                            "Windows capture byte accounting failed; recording must stop");
        return FALSE;
    }
    return TRUE;
}

static gboolean device_basename(const gchar *name)
{
    /* Win32 reserves device stems even with an extension, and recognizes the
     * superscript digits in COM/LPT aliases too. Reject before any creation.
     */
    g_autofree gchar *stem = g_strndup(name, strcspn(name, "."));
    g_strchomp(stem);
    static const char *const devices[] = {
        "CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$", NULL
    };
    for (guint i = 0; devices[i]; ++i)
        if (g_ascii_strcasecmp(stem, devices[i]) == 0) return TRUE;
    if (g_ascii_strncasecmp(stem, "COM", 3) &&
        g_ascii_strncasecmp(stem, "LPT", 3)) return FALSE;
    const gchar *digit = stem + 3;
    return (digit[0] >= '1' && digit[0] <= '9' && !digit[1]) ||
        !strcmp(digit, "\302\271") || !strcmp(digit, "\302\262") || !strcmp(digit, "\302\263");
}

static gboolean valid_basename(const gchar *name)
{
    gsize length = strlen(name);
    if (!length || name[length - 1] == '.' || name[length - 1] == ' ' ||
        device_basename(name)) return FALSE;
    for (const guchar *p = (const guchar *)name; *p; ++p)
        if (*p < 32 || strchr("<>:\"/\\|?*", *p)) return FALSE;
    return TRUE;
}

TioCaptureRetention *tio_capture_retention_new(const char *base_path, GError **error)
{
    if (!base_path || !*base_path || !g_utf8_validate(base_path, -1, NULL) ||
        !g_path_is_absolute(base_path)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "Choose an absolute Windows capture path in an existing directory");
        return NULL;
    }
    /* Device/extended namespaces bypass ordinary Win32 path rules. This API
     * accepts ordinary local/UNC paths from the user's file chooser only.
     */
    g_autofree gchar *normalized = g_strdup(base_path);
    for (gchar *p = normalized; *p; ++p) if (*p == '\\') *p = '/';
    gsize length = strlen(normalized);
    g_autofree gchar *base = g_path_get_basename(base_path);
    if (normalized[length - 1] == '/' || g_str_has_prefix(normalized, "//./") ||
        g_str_has_prefix(normalized, "//?/") || !valid_basename(base)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME,
                            "Choose a regular Windows capture filename, not a device or stream");
        return NULL;
    }
    g_autoptr(GFile) file = g_file_new_for_path(base_path);
    g_autoptr(GFile) parent = g_file_get_parent(file);
    if (!parent || !g_file_is_native(parent)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                            "Windows capture requires a user-selected native directory");
        return NULL;
    }
    g_autoptr(GFileInfo) info = g_file_query_info(parent,
        G_FILE_ATTRIBUTE_STANDARD_TYPE, G_FILE_QUERY_INFO_NONE, NULL, error);
    if (!info) {
        g_prefix_error(error, "Could not inspect selected Windows capture directory: ");
        return NULL;
    }
    if (g_file_info_get_file_type(info) != G_FILE_TYPE_DIRECTORY) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_DIRECTORY,
                            "Selected Windows capture parent is not a directory");
        return NULL;
    }
    TioCaptureRetention *retention = g_new0(TioCaptureRetention, 1);
    retention->parent = g_steal_pointer(&parent);
    retention->base = g_steal_pointer(&base);
    return retention;
}

void tio_capture_retention_free(TioCaptureRetention *retention)
{
    if (!retention) return;
    g_clear_object(&retention->parent);
    g_free(retention->base);
    g_free(retention);
}

gboolean tio_capture_retention_automatic(const TioCaptureRetention *retention)
{
    (void)retention;
    return FALSE;
}

GOutputStream *tio_win_capture_open_part(TioCaptureRetention *retention,
                                       guint serial, gchar **path, GError **error)
{
    if (path) *path = NULL;
    if (!valid_retention(retention, error)) return NULL;
    if (!path) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "Windows capture requires a part path result");
        return NULL;
    }
    g_autofree gchar *name = serial ?
        g_strdup_printf("%s.part%04u", retention->base, serial) : g_strdup(retention->base);
    g_autoptr(GFile) file = g_file_get_child(retention->parent, name);
    g_autofree gchar *final_path = g_file_get_path(file);
    if (!final_path) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                            "Windows capture part has no native path");
        return NULL;
    }
    /* No existence precheck, replacement stream, temporary rename or reopen.
     * G_IO_ERROR_EXISTS is preserved for every conflicting final name.
     */
    GFileOutputStream *stream = g_file_create(file, G_FILE_CREATE_PRIVATE, NULL, error);
    if (!stream) {
        g_prefix_error(error, "Could not exclusively create Windows capture part '%s': ", final_path);
        return NULL;
    }
    retention->have_part = TRUE;
    *path = g_steal_pointer(&final_path);
    return G_OUTPUT_STREAM(stream);
}

gboolean tio_win_capture_has_space(TioCaptureRetention *retention,
                                   gsize length, guint64 limit, GError **error)
{
    if (!valid_retention(retention, error)) return FALSE;
    if (!limit) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "Windows capture requires a nonzero total byte limit");
        return FALSE;
    }
    /* Subtraction checks both the hard cap and addition overflow, even when
     * limit == G_MAXUINT64. Count headers, events, footers and partial writes.
     */
    if (retention->bytes > limit || (guint64)length > limit - retention->bytes) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE,
                    "Windows capture total byte limit reached (%" G_GUINT64_FORMAT
                    " written, %" G_GSIZE_FORMAT " requested, %" G_GUINT64_FORMAT
                    " allowed); recording stopped without deleting files",
                    retention->bytes, length, limit);
        return FALSE;
    }
    return TRUE;
}

void tio_capture_retention_written(TioCaptureRetention *retention, gsize bytes,
                                  gboolean complete_event)
{
    (void)complete_event;
    g_return_if_fail(retention != NULL);
    if (!retention->have_part || (guint64)bytes > G_MAXUINT64 - retention->bytes) {
        /* The shared void ABI cannot report errors. Latch failure so the next
         * preflight/prune refuses further writes, and never wrap the counter.
         */
        retention->accounting_failed = TRUE;
        return;
    }
    retention->bytes += (guint64)bytes;
}

gboolean tio_capture_retention_prune(TioCaptureRetention *retention, guint keep_files,
                                    guint64 disk_limit, GError **error)
{
    (void)keep_files;
    if (!valid_retention(retention, error)) return FALSE;
    if (retention->bytes > disk_limit) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE,
                            "Windows capture exceeded its total byte limit; recording must stop");
        return FALSE;
    }
    /* Compatibility hook only: the PRE-WRITE check enforces the hard cap.
     * Never unlink, rename, truncate or reset historical byte accounting.
     */
    return TRUE;
}
