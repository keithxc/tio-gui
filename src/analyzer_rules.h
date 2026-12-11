/* SPDX-License-Identifier: GPL-3.0-only */
/* Private implementation included only by analyzer.c. */
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <sys/stat.h>
#ifdef G_OS_WIN32
#include <io.h>
#else
#include <unistd.h>
#endif
/* A portable declarative parser preset, with no executable actions. */
static gchar *rules_export(Analyzer *view)
{
    g_autoptr(GKeyFile) file = g_key_file_new();
    g_key_file_set_integer(file, "parser", "version", 1);
    g_key_file_set_string(file, "parser", "trigger", gtk_editable_get_text(GTK_EDITABLE(view->filter_entry)));
    g_key_file_set_boolean(file, "parser", "regex", gtk_check_button_get_active(view->regex));
    g_key_file_set_boolean(file, "parser", "case-sensitive", gtk_check_button_get_active(view->sensitive));
    g_key_file_set_string(file, "parser", "extract", gtk_editable_get_text(GTK_EDITABLE(view->extract_entry)));
    g_key_file_set_string(file, "parser", "fields", gtk_editable_get_text(GTK_EDITABLE(view->fields_entry)));
    guint mask = 0;
    for (guint i = 0; i < TIO_LOG_LEVELS; ++i) if (gtk_check_button_get_active(view->levels[i])) mask |= 1u << i;
    g_key_file_set_integer(file, "parser", "levels", (gint)mask);
    g_key_file_set_integer(file, "parser", "points", gtk_spin_button_get_value_as_int(view->point_limit));
    return g_key_file_to_data(file, NULL, NULL);
}
static gboolean rules_import(Analyzer *view, const char *text, gsize length, GError **error)
{
    g_autoptr(GKeyFile) file = g_key_file_new();
    if (length > 65536 || memchr(text, 0, length)) {
        g_set_error_literal(error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_INVALID_VALUE, "Parser rules must fit in 64 KiB without NUL bytes"); return FALSE;
    }
    if (!g_key_file_load_from_data(file, text, length, G_KEY_FILE_NONE, error)) return FALSE;
    g_autoptr(GError) invalid = NULL;
#define RULE_GET(type, key) g_key_file_get_##type(file, "parser", key, &invalid)
#define RULE_CHECK() do { if (invalid) { g_propagate_error(error, g_steal_pointer(&invalid)); return FALSE; } } while (0)
    g_autofree gchar *trigger = RULE_GET(string, "trigger"); RULE_CHECK();
    g_autofree gchar *extract = RULE_GET(string, "extract"); RULE_CHECK();
    g_autofree gchar *fields = RULE_GET(string, "fields"); RULE_CHECK();
    gint version = RULE_GET(integer, "version"); RULE_CHECK();
    gint levels = RULE_GET(integer, "levels"); RULE_CHECK();
    gint points = RULE_GET(integer, "points"); RULE_CHECK();
    gboolean regex = RULE_GET(boolean, "regex"); RULE_CHECK();
    gboolean sensitive = RULE_GET(boolean, "case-sensitive"); RULE_CHECK();
    if (version != 1 || !trigger || !extract || !fields || strlen(trigger) > 1024 || strlen(extract) > 1024 ||
        strlen(fields) > 1024 || levels < 0 || levels > 127 || points < 10 || points > 5000) {
        g_set_error_literal(error, G_KEY_FILE_ERROR, G_KEY_FILE_ERROR_INVALID_VALUE, "Invalid parser rule fields or version"); return FALSE;
    }
    TioLogFilter *filter = tio_log_filter_new(trigger, regex, sensitive, (guint)levels, error);
    if (!filter) return FALSE;
    tio_log_filter_free(filter);
    if (*extract) {
        filter = tio_log_filter_new(extract, TRUE, TRUE, 127, error);
        if (!filter) return FALSE;
        tio_log_filter_free(filter);
    }
    if (!view) return TRUE; /* Shared validation for export and import. */
#undef RULE_GET
#undef RULE_CHECK
    view->updating = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(view->filter_entry), trigger);
    gtk_editable_set_text(GTK_EDITABLE(view->extract_entry), extract);
    gtk_editable_set_text(GTK_EDITABLE(view->fields_entry), fields);
    gtk_check_button_set_active(view->regex, regex); gtk_check_button_set_active(view->sensitive, sensitive);
    for (guint i = 0; i < TIO_LOG_LEVELS; ++i) gtk_check_button_set_active(view->levels[i], (levels & (1 << i)) != 0);
    gtk_spin_button_set_value(view->point_limit, points);
    view->updating = FALSE; apply_filter(NULL, view);
    return TRUE;
}
typedef struct {
    GWeakRef window;
    gboolean save;
    gchar *snapshot;
    GFile *file;
    guint serial;
} RuleRequest;
static void rule_request_free(gpointer data)
{
    RuleRequest *request = data;
    g_weak_ref_clear(&request->window);
    g_clear_object(&request->file);
    g_free(request->snapshot); g_free(request);
}

/* Called on a worker thread. Verify the opened local object, never a path
 * query followed by a potentially blocking open on the GTK thread. */
static void rules_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    RuleRequest *request = data;
    g_autoptr(GError) error = NULL;
    if (request->save) {
        if (g_file_replace_contents(request->file, request->snapshot, strlen(request->snapshot),
                NULL, FALSE, G_FILE_CREATE_PRIVATE, NULL, cancel, &error))
            g_task_return_boolean(task, TRUE);
        else g_task_return_error(task, g_steal_pointer(&error));
        return;
    }
    g_autofree gchar *path = g_file_get_path(request->file);
    if (!path) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Choose a local parser rule file"); return;
    }
    int flags = O_RDONLY;
#ifdef O_NONBLOCK
    flags |= O_NONBLOCK;
#endif
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef O_BINARY
    flags |= O_BINARY;
#endif
    int fd = g_open(path, flags, 0);
    if (fd < 0) {
        g_task_return_new_error(task, G_IO_ERROR, g_io_error_from_errno(errno), "%s", g_strerror(errno)); return;
    }
    GStatBuf info;
    gchar text[65537]; gsize length = 0;
    gboolean ok = fstat(fd, &info) == 0 && S_ISREG(info.st_mode);
    while (ok && length < sizeof text) {
        if (g_cancellable_set_error_if_cancelled(cancel, &error)) { ok = FALSE; break; }
        gssize count = read(fd, text + length, sizeof text - length);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) { ok = FALSE; break; }
        if (!count) break;
        length += (gsize)count;
    }
    if (close(fd) != 0) ok = FALSE;
    if (!ok || length > 65536) {
        if (error) g_task_return_error(task, g_steal_pointer(&error));
        else g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Choose a regular parser rule file up to 64 KiB");
        return;
    }
    if (!rules_import(NULL, text, length, &error)) {
        g_task_return_error(task, g_steal_pointer(&error)); return;
    }
    g_task_return_pointer(task, g_strndup(text, length), g_free);
}
static void rules_done(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; (void)data;
    RuleRequest *request = g_task_get_task_data(G_TASK(result));
    g_autoptr(GError) error = NULL;
    g_autofree gchar *text = NULL;
    gboolean ok = request->save ? g_task_propagate_boolean(G_TASK(result), &error)
        : (text = g_task_propagate_pointer(G_TASK(result), &error)) != NULL;
    g_autoptr(GObject) window = g_weak_ref_get(&request->window);
    if (!window || !gtk_widget_get_visible(GTK_WIDGET(window))) return;
    Analyzer *view = g_object_get_data(window, "analyzer");
    if (request->serial != view->rules_serial) return;
    if (ok && !request->save) ok = rules_import(view, text, strlen(text), &error);
    gtk_label_set_text(view->status, ok ? (request->save ? _("Parser rules saved") : _("Parser rules loaded"))
        : error ? error->message : _("Choose a valid parser rule file up to 64 KiB"));
}
static void rules_file_selected(GObject *source, GAsyncResult *result, gpointer data)
{
    RuleRequest *request = data;
    g_autoptr(GError) error = NULL;
    request->file = request->save ? gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error)
        : gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    g_autoptr(GObject) window = g_weak_ref_get(&request->window);
    if (!window || !gtk_widget_get_visible(GTK_WIDGET(window)) || !request->file) {
        rule_request_free(request); return;
    }
    Analyzer *view = g_object_get_data(window, "analyzer");
    if (request->serial != view->rules_serial) { rule_request_free(request); return; }
    g_autoptr(GTask) task = g_task_new(NULL, view->rule_cancel, rules_done, NULL);
    g_task_set_task_data(task, request, rule_request_free);
    g_task_run_in_thread(task, rules_worker);
}
static void rules_choose(GtkButton *button, gpointer data)
{
    Analyzer *view = data;
    gboolean save = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "save"));
    g_autofree gchar *snapshot = save ? rules_export(view) : NULL;
    g_autoptr(GError) error = NULL;
    if (save && !rules_import(NULL, snapshot, strlen(snapshot), &error)) {
        gtk_label_set_text(view->status, error->message); return;
    }
    RuleRequest *request = g_new0(RuleRequest, 1);
    g_weak_ref_init(&request->window, view->window);
    request->save = save; request->snapshot = g_steal_pointer(&snapshot);
    request->serial = ++view->rules_serial;
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    if (save) {
        gtk_file_dialog_set_initial_name(dialog, "board.tiorules");
        gtk_file_dialog_save(dialog, GTK_WINDOW(view->window), NULL, rules_file_selected, request);
    } else gtk_file_dialog_open(dialog, GTK_WINDOW(view->window), NULL, rules_file_selected, request);
}
