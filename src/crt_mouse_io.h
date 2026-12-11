/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#define SNIPPET_ATTRIBUTES "standard::type,standard::is-symlink,id::file,etag::value,time::modified,time::modified-usec,standard::size"
static GFileInfo *snippet_info(GFile *file, GError **error)
{
    GFileInfo *info = g_file_query_info(file, SNIPPET_ATTRIBUTES, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, error);
    if (!info && g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) { g_clear_error(error); return NULL; }
    if (info && (g_file_info_get_is_symlink(info) || g_file_info_get_file_type(info) != G_FILE_TYPE_REGULAR)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_REGULAR_FILE, "Choose a regular file; symbolic links and special files are not supported");
        g_clear_object(&info);
    }
    return info;
}
static gboolean snippet_same(GFileInfo *a, GFileInfo *b)
{
    if (!a || !b) return a == b;
    const char *attrs[] = {G_FILE_ATTRIBUTE_ID_FILE, G_FILE_ATTRIBUTE_ETAG_VALUE,
        G_FILE_ATTRIBUTE_TIME_MODIFIED, G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC, G_FILE_ATTRIBUTE_STANDARD_SIZE};
    for (guint i = 0; i < G_N_ELEMENTS(attrs); ++i) {
        g_autofree gchar *x = g_file_info_get_attribute_as_string(a, attrs[i]);
        g_autofree gchar *y = g_file_info_get_attribute_as_string(b, attrs[i]);
        if (g_strcmp0(x, y)) return FALSE;
    }
    return TRUE;
}
/* Never open the destination for writing: FIFO/device/symlink substitution
 * cannot block or redirect bytes. Write a private sibling and rename it.
 * NO_FALLBACK prevents GIO falling back to copying into the destination. */
static gboolean snippet_write(Request *r, GError **error)
{
    g_autoptr(GFileInfo) current = snippet_info(r->file, error);
    if (*error) return FALSE;
    if (!snippet_same(r->original, current)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG, "Snippet destination changed; choose it again"); return FALSE;
    }
    g_autoptr(GFile) parent = g_file_get_parent(r->file);
    if (!parent) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME, "Choose a local snippet file"); return FALSE;
    }
    g_autofree gchar *uuid = g_uuid_string_random();
    g_autofree gchar *name = g_strconcat(".tio-snippet-", uuid, NULL);
    g_autoptr(GFile) stage = g_file_get_child(parent, name);
    g_autoptr(GFileOutputStream) stream = g_file_create(stage, G_FILE_CREATE_PRIVATE, NULL, error);
    if (!stream) return FALSE;
    gsize length; const char *bytes = g_bytes_get_data(r->bytes, &length);
    gboolean ok = g_output_stream_write_all(G_OUTPUT_STREAM(stream), bytes, length, NULL, NULL, error);
    if (!g_output_stream_close(G_OUTPUT_STREAM(stream), NULL, ok ? error : NULL)) ok = FALSE;
    g_clear_object(&current);
    if (ok) {
        current = snippet_info(r->file, error);
        ok = !*error && snippet_same(r->original, current);
        if (!ok && !*error) g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG, "Snippet destination changed; choose it again");
    }
    if (ok) ok = g_file_move(stage, r->file, G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_NO_FALLBACK_FOR_MOVE |
        (r->original ? G_FILE_COPY_OVERWRITE : G_FILE_COPY_NONE), NULL, NULL, NULL, error);
    if (!ok) g_file_delete(stage, NULL, NULL);
    return ok;
}
static void save_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source; (void)cancel; Request *r = data; g_autoptr(GError) error = NULL;
    if (snippet_write(r, &error)) g_task_return_boolean(task, TRUE);
    else g_task_return_error(task, g_steal_pointer(&error));
}
static void saved(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; (void)data; GTask *task = G_TASK(result); Request *r = g_task_get_task_data(task);
    g_autoptr(GError) error = NULL; gboolean ok = g_task_propagate_boolean(task, &error);
    request_status(r, ok ? request_tr(r, "Selection saved to log snippet") : error->message);
}
static void save_start(Request *r)
{
    g_autoptr(GtkWidget) host = request_host(r);
    if (!host) { request_free(r); return; }
    g_autoptr(GTask) task = g_task_new(NULL, NULL, saved, NULL);
    g_task_set_task_data(task, r, request_free); g_task_run_in_thread(task, save_worker);
}
static void overwrite_confirmed(GObject *source, GAsyncResult *result, gpointer data)
{
    Request *r = data;
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL) == 1) save_start(r);
    else request_free(r);
}
static void inspect_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source; (void)cancel; Request *r = data; g_autoptr(GError) error = NULL;
    if (!g_file_is_native(r->file)) g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Choose a local snippet file");
    else r->original = snippet_info(r->file, &error);
    if (error) g_task_return_error(task, g_steal_pointer(&error)); else g_task_return_boolean(task, TRUE);
}
static void inspected(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; (void)data; GTask *task = G_TASK(result); Request *r = g_task_get_task_data(task);
    g_autoptr(GError) error = NULL; gboolean ok = g_task_propagate_boolean(task, &error);
    g_autoptr(GtkWidget) host = request_host(r);
    if (!ok || !host) { if (error) request_status(r, error->message); request_free(r); return; }
    if (r->original) {
        GtkRoot *root = gtk_widget_get_root(host); if (!GTK_IS_WINDOW(root)) { request_free(r); return; }
        g_autoptr(GtkAlertDialog) dialog = gtk_alert_dialog_new("%s", request_tr(r, "Replace the existing snippet file?"));
        const char *buttons[] = {request_tr(r, "Cancel"), request_tr(r, "Replace"), NULL};
        gtk_alert_dialog_set_buttons(dialog, buttons); gtk_alert_dialog_set_cancel_button(dialog, 0);
        gtk_alert_dialog_set_default_button(dialog, 0);
        g_task_set_task_data(task, NULL, NULL); /* transfer request, without freeing */
        gtk_alert_dialog_choose(dialog, GTK_WINDOW(root), NULL, overwrite_confirmed, r);
    } else {
        g_task_set_task_data(task, NULL, NULL);
        save_start(r);
    }
}
static void chosen(GObject *source, GAsyncResult *result, gpointer data)
{
    Request *r = data; g_autoptr(GError) error = NULL;
    r->file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error);
    g_autoptr(GtkWidget) host = request_host(r);
    if (!r->file || !host) { request_free(r); return; }
    g_autoptr(GTask) task = g_task_new(NULL, NULL, inspected, NULL);
    /* inspect callback transfers ownership to confirmation or save task. */
    g_task_set_task_data(task, r, NULL); g_task_run_in_thread(task, inspect_worker);
}
