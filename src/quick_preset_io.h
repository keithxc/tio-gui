/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gio/gio.h>

/* Header-local so the console and its existing test target need no new wiring.
 * All continuations run on the initiating main context; no GTK is used here. */
#define TIO_QUICK_PRESET_LIMIT ((gsize)1024 * 1024)
#define TIO_QUICK_REQUEST_KEY "tio-quick-preset-request"

static inline void tio_quick_request_release(gpointer data)
{
    g_cancellable_cancel(data);
    g_object_unref(data);
}
static inline void tio_quick_request_cancel(GObject *editor)
{
    g_object_set_data(editor, TIO_QUICK_REQUEST_KEY, NULL);
}
static inline GCancellable *tio_quick_request_begin(GObject *editor)
{
    tio_quick_request_cancel(editor);
    GCancellable *cancel = g_cancellable_new();
    g_object_set_data_full(editor, TIO_QUICK_REQUEST_KEY,
                          g_object_ref(cancel), tio_quick_request_release);
    return cancel;
}
static inline gboolean tio_quick_request_current(GObject *editor, GCancellable *cancel)
{
    return !g_cancellable_is_cancelled(cancel) &&
        g_object_get_data(editor, TIO_QUICK_REQUEST_KEY) == cancel;
}

typedef struct {
    GInputStream *stream;
    GByteArray *bytes;
    GError *error;
    gsize limit;
} TioQuickRead;
static inline void tio_quick_read_free(gpointer data)
{
    TioQuickRead *read = data;
    g_clear_object(&read->stream);
    g_clear_pointer(&read->bytes, g_byte_array_unref);
    g_clear_error(&read->error);
    g_free(read);
}
static void tio_quick_read_next(GTask *task);
static void tio_quick_read_closed(GObject *source, GAsyncResult *result, gpointer data)
{
    GTask *task = data;
    TioQuickRead *read = g_task_get_task_data(task);
    g_autoptr(GError) error = NULL;
    gboolean closed = g_input_stream_close_finish(G_INPUT_STREAM(source), result, &error);
    if (read->error) g_task_return_error(task, g_steal_pointer(&read->error));
    else if (!closed) g_task_return_error(task, g_steal_pointer(&error));
    else g_task_return_pointer(task, g_byte_array_free_to_bytes(g_steal_pointer(&read->bytes)),
                               (GDestroyNotify)g_bytes_unref);
    g_object_unref(task);
}
static void tio_quick_read_close(GTask *task)
{
    TioQuickRead *read = g_task_get_task_data(task);
    /* Cleanup must still close the opened stream after cancellation. */
    g_input_stream_close_async(read->stream, G_PRIORITY_DEFAULT, NULL,
                              tio_quick_read_closed, task);
}
static void tio_quick_read_chunk(GObject *source, GAsyncResult *result, gpointer data)
{
    GTask *task = data;
    TioQuickRead *read = g_task_get_task_data(task);
    g_autoptr(GBytes) chunk = g_input_stream_read_bytes_finish(G_INPUT_STREAM(source), result, &read->error);
    if (!chunk) { tio_quick_read_close(task); return; }
    gsize size = 0;
    const guint8 *bytes = g_bytes_get_data(chunk, &size);
    if (size > read->limit - read->bytes->len) {
        g_set_error(&read->error, G_IO_ERROR, G_IO_ERROR_NO_SPACE,
                    "Button group exceeds %zu MiB", read->limit / (1024 * 1024));
        tio_quick_read_close(task);
    } else if (!size) tio_quick_read_close(task);
    else {
        g_byte_array_append(read->bytes, bytes, size);
        tio_quick_read_next(task);
    }
}
static void tio_quick_read_next(GTask *task)
{
    TioQuickRead *read = g_task_get_task_data(task);
    /* A one-byte probe distinguishes exact-limit EOF from excess data. */
    gsize count = MIN((gsize)16384, read->limit - read->bytes->len + 1);
    g_input_stream_read_bytes_async(read->stream, count, G_PRIORITY_DEFAULT,
        g_task_get_cancellable(task), tio_quick_read_chunk, task);
}
static void tio_quick_read_opened(GObject *source, GAsyncResult *result, gpointer data)
{
    GTask *task = data;
    TioQuickRead *read = g_task_get_task_data(task);
    read->stream = G_INPUT_STREAM(g_file_read_finish(G_FILE(source), result, &read->error));
    if (read->stream) tio_quick_read_next(task);
    else {
        g_task_return_error(task, g_steal_pointer(&read->error));
        g_object_unref(task);
    }
}
static inline void tio_quick_preset_read_bounded(GFile *file, gsize limit, GCancellable *cancel,
                                              GAsyncReadyCallback callback, gpointer data)
{
    GTask *task = g_task_new(file, cancel, callback, data);
    TioQuickRead *read = g_new0(TioQuickRead, 1);
    read->limit = limit;
    read->bytes = g_byte_array_new();
    g_task_set_task_data(task, read, tio_quick_read_free);
    g_file_read_async(file, G_PRIORITY_DEFAULT, cancel, tio_quick_read_opened, task);
}
static inline void tio_quick_preset_read_async(GFile *file, GCancellable *cancel,
                                              GAsyncReadyCallback callback, gpointer data)
{
    tio_quick_preset_read_bounded(file, TIO_QUICK_PRESET_LIMIT, cancel, callback, data);
}
static inline GBytes *tio_quick_preset_read_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}

static void tio_quick_write_done(GObject *source, GAsyncResult *result, gpointer data)
{
    GTask *task = data;
    g_autoptr(GError) error = NULL;
    if (g_file_replace_contents_finish(G_FILE(source), result, NULL, &error))
        g_task_return_boolean(task, TRUE);
    else g_task_return_error(task, g_steal_pointer(&error));
    g_object_unref(task);
}
static inline void tio_quick_preset_write_bounded(GFile *file, GBytes *bytes, gsize limit,
    GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    GTask *task = g_task_new(file, cancel, callback, data);
    if (g_bytes_get_size(bytes) > limit) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NO_SPACE,
                               "Button group exceeds %zu MiB", limit / (1024 * 1024));
        g_object_unref(task);
        return;
    }
    g_file_replace_contents_bytes_async(file, bytes, NULL, FALSE, G_FILE_CREATE_PRIVATE,
                                         cancel, tio_quick_write_done, task);
}
static inline void tio_quick_preset_write_async(GFile *file, GBytes *bytes,
    GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    tio_quick_preset_write_bounded(file, bytes, TIO_QUICK_PRESET_LIMIT, cancel, callback, data);
}
static inline gboolean tio_quick_preset_write_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}
