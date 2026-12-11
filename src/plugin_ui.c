/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "plugin_ui.h"
#include "dialog_layout.h"
#include "ui_adaptive_controls.h"
#include "ui_vertical_layout.h"
#include "plugin.h"
#include <string.h>
#include <glib/gstdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#else
#include "ui_language.h"
#endif
typedef struct {
    GtkWidget *window, *run;
    GtkTextView *source, *output;
    GtkDropDown *language;
    gchar *input;
    GCancellable *cancel, *io_cancel;
    guint64 revision;
} Editor;
static void editor_free(gpointer data)
{
    Editor *editor = data;
    if (editor->cancel) g_cancellable_cancel(editor->cancel);
    if (editor->io_cancel) g_cancellable_cancel(editor->io_cancel);
    g_clear_object(&editor->io_cancel);
    g_clear_object(&editor->cancel); g_free(editor->input); g_free(editor);
}
typedef struct { GWeakRef window; guint64 revision; } RunRequest;
static void completed(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; RunRequest *request = data;
    guint64 revision = request->revision;
    g_autoptr(GObject) window = g_weak_ref_get(&request->window);
    g_weak_ref_clear(&request->window); g_free(request);
    g_autoptr(GError) error = NULL;
    g_autofree gchar *output = tio_plugin_run_finish(result, &error);
    if (!window || !gtk_widget_get_visible(GTK_WIDGET(window))) return;
    Editor *editor = g_object_get_data(window, "plugin-editor");
    if (revision == editor->revision)
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(editor->output), output ? output : error->message, -1);
    gtk_widget_set_sensitive(editor->run, TRUE); g_clear_object(&editor->cancel);
}
static gchar *source_text(Editor *editor)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(editor->source);
    GtkTextIter begin, end; gtk_text_buffer_get_bounds(buffer, &begin, &end);
    return gtk_text_buffer_get_text(buffer, &begin, &end, FALSE);
}
static void run(GtkButton *button, gpointer data)
{
    (void)button; Editor *editor = data;
    if (editor->cancel) return;
    g_autofree gchar *source = source_text(editor);
    editor->cancel = g_cancellable_new(); gtk_widget_set_sensitive(editor->run, FALSE);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(editor->output), _("Running isolated plugin…"), -1);
    RunRequest *weak = g_new0(RunRequest, 1); g_weak_ref_init(&weak->window, editor->window); weak->revision = editor->revision;
    tio_plugin_run_async(gtk_drop_down_get_selected(editor->language), source, editor->input, editor->cancel, completed, weak);
}
typedef struct { GWeakRef window; gboolean save; gchar *text; GFile *file; } FileRequest;
static void file_request_free(gpointer data)
{
    FileRequest *request = data; g_weak_ref_clear(&request->window);
    g_free(request->text); g_clear_object(&request->file); g_free(request);
}
static gboolean plugin_text_valid(const char *text, gsize length)
{
    return length <= 65536 && !memchr(text, 0, length) && g_utf8_validate(text, length, NULL);
}
static gchar *read_plugin(GFile *file, GCancellable *cancel, GError **error)
{
    gchar bytes[65537]; gsize length = 0;
    g_autofree gchar *path = g_file_get_path(file);
    if (path) {
        int fd = g_open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC, 0);
        if (fd < 0) { g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "%s", g_strerror(errno)); return NULL; }
        struct stat st;
        gboolean regular = fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
        if (!regular) { close(fd); g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                                       "Choose a regular plugin file"); return NULL; }
        while (length < sizeof bytes) {
            if (g_cancellable_set_error_if_cancelled(cancel, error)) break;
            ssize_t n = read(fd, bytes + length, sizeof bytes - length);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) { g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "%s", g_strerror(errno)); break; }
            if (!n) break;
            length += n;
        }
        close(fd);
        if (*error) return NULL;
    } else {
        g_autoptr(GFileInputStream) stream = g_file_read(file, cancel, error);
        if (!stream || !g_input_stream_read_all(G_INPUT_STREAM(stream), bytes, sizeof bytes, &length, cancel, error)) return NULL;
    }
    if (!plugin_text_valid(bytes, length)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Choose a UTF-8 plugin file up to 64 KiB"); return NULL;
    }
    return g_strndup(bytes, length);
}
static void file_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source; FileRequest *request = data; g_autoptr(GError) error = NULL;
    if (request->save) {
        if (!plugin_text_valid(request->text, strlen(request->text)))
            g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Plugin source must be UTF-8 text up to 64 KiB");
        else if (g_file_replace_contents(request->file, request->text, strlen(request->text), NULL, FALSE,
                                        G_FILE_CREATE_PRIVATE, NULL, cancel, &error)) {
            g_task_return_pointer(task, g_strdup(""), g_free); return;
        }
    } else {
        gchar *text = read_plugin(request->file, cancel, &error);
        if (text) { g_task_return_pointer(task, text, g_free); return; }
    }
    g_task_return_error(task, g_steal_pointer(&error));
}
static void file_completed(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; (void)data; GTask *task = G_TASK(result);
    FileRequest *request = g_task_get_task_data(task);
    g_autoptr(GObject) window = g_weak_ref_get(&request->window);
    g_autoptr(GError) error = NULL;
    g_autofree gchar *text = g_task_propagate_pointer(task, &error);
    if (!window || !gtk_widget_get_visible(GTK_WIDGET(window))) return;
    Editor *editor = g_object_get_data(window, "plugin-editor");
    if (editor->io_cancel != g_task_get_cancellable(task)) return;
    g_clear_object(&editor->io_cancel);
    if (text && !request->save) {
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(editor->source), text, -1);
        g_autofree gchar *name = g_file_get_basename(request->file);
        gtk_drop_down_set_selected(editor->language, name && g_str_has_suffix(name, ".lua") ? 0 : 1);
    }
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(editor->output), text ?
        (request->save ? _("Plugin saved") : _("Plugin loaded; review and run")) : error->message, -1);
}
static void file_selected(GObject *source, GAsyncResult *result, gpointer data)
{
    FileRequest *request = data;
    g_autoptr(GObject) window = g_weak_ref_get(&request->window);
    g_autoptr(GError) error = NULL;
    request->file = request->save ? gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error)
        : gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    if (!window || !gtk_widget_get_visible(GTK_WIDGET(window)) || !request->file) { file_request_free(request); return; }
    Editor *editor = g_object_get_data(window, "plugin-editor");
    if (editor->io_cancel) g_cancellable_cancel(editor->io_cancel);
    g_clear_object(&editor->io_cancel); editor->io_cancel = g_cancellable_new();
    g_autoptr(GTask) task = g_task_new(NULL, editor->io_cancel, file_completed, NULL);
    g_task_set_task_data(task, request, file_request_free); g_task_run_in_thread(task, file_worker);
}
static void choose(GtkButton *button, gpointer data)
{
    Editor *editor = data;
    FileRequest *request = g_new0(FileRequest, 1); g_weak_ref_init(&request->window, editor->window);
    request->save = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "save"));
    request->text = request->save ? source_text(editor) : NULL;
    if (request->save && !plugin_text_valid(request->text, strlen(request->text))) {
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(editor->output), _("Choose a UTF-8 plugin file up to 64 KiB"), -1);
        file_request_free(request); return;
    }
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    if (request->save) {
        gtk_file_dialog_set_initial_name(dialog, gtk_drop_down_get_selected(editor->language) ? "board.js" : "board.lua");
        gtk_file_dialog_save(dialog, GTK_WINDOW(editor->window), NULL, file_selected, request);
    } else gtk_file_dialog_open(dialog, GTK_WINDOW(editor->window), NULL, file_selected, request);
}
static GtkTextView *text_area(GtkWidget *box, const char *text, gboolean editable)
{
    GtkTextView *view = GTK_TEXT_VIEW(gtk_text_view_new());
    gtk_text_view_set_monospace(view, TRUE); gtk_text_view_set_editable(view, editable);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(view), text, -1);
    GtkWidget *scroll = gtk_scrolled_window_new(); gtk_widget_set_vexpand(scroll, TRUE);
    /* The three editors share spare height. On a small screen each can
     * shrink to a scrollable text viewport at the active font size. */
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(view));
    gtk_box_append(GTK_BOX(box), scroll); return view;
}
static void source_changed(GObject *object, gpointer data)
{
    (void)object; ((Editor *)data)->revision++;
}
static void language_changed(GObject *object, GParamSpec *pspec, gpointer data)
{
    (void)pspec; source_changed(object, data);
}
GtkWidget *tio_plugin_window(GtkWindow *parent, const char *input)
{
    Editor *editor = g_new0(Editor, 1); editor->input = g_strdup(input);
    editor->window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(editor->window), _("Analysis plugin"));
    gtk_window_set_transient_for(GTK_WINDOW(editor->window), parent);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(editor->window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(editor->window), 720, 640);
    g_object_set_data_full(G_OBJECT(editor->window), "plugin-editor", editor, editor_free);
    GtkWidget *box = tio_ui_vertical(8);
    gtk_widget_set_margin_start(box, 12); gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 12); gtk_widget_set_margin_bottom(box, 12);
    tio_dialog_scroll_content(GTK_WINDOW(editor->window), box);
    GtkWidget *hint = gtk_label_new(_("API 1: define transform(input). Lua returns text; JavaScript returns text or a JSON value. Runs on this entry snapshot with a 2-second deadline and 64 KiB output limit."));
    tio_dialog_wrap(GTK_LABEL(hint)); gtk_box_append(GTK_BOX(box), hint);
    GtkWidget *row = tio_adaptive_wrap_box_new(6);
    const char *languages[] = {"Lua 5.4", "JavaScript", NULL};
    editor->language = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(languages));
    tio_adaptive_dropdown_configure(editor->language, FALSE);
    gtk_drop_down_set_selected(editor->language, 1); tio_adaptive_wrap_box_append(row, GTK_WIDGET(editor->language));
    const char *labels[] = {_("Load plugin…"), _("Save plugin…")};
    for (guint i = 0; i < 2; ++i) {
        GtkWidget *button = gtk_button_new_with_label(labels[i]);
        g_object_set_data(G_OBJECT(button), "save", GINT_TO_POINTER(i));
        g_signal_connect(button, "clicked", G_CALLBACK(choose), editor); tio_adaptive_wrap_box_append(row, button);
    }
    editor->run = gtk_button_new_with_label(_("Run on entry"));
    g_signal_connect(editor->run, "clicked", G_CALLBACK(run), editor); tio_adaptive_wrap_box_append(row, editor->run);
    gtk_box_append(GTK_BOX(box), row);
    gtk_box_append(GTK_BOX(box), gtk_label_new(_("Input snapshot"))); text_area(box, input, FALSE);
    gtk_box_append(GTK_BOX(box), gtk_label_new(_("Plugin source")));
    editor->source = text_area(box, "function transform(input) {\n  return {text: input, length: input.length};\n}\n", TRUE);
    gtk_box_append(GTK_BOX(box), gtk_label_new(_("Result"))); editor->output = text_area(box, "", FALSE);
    g_signal_connect(gtk_text_view_get_buffer(editor->source), "changed", G_CALLBACK(source_changed), editor);
    g_signal_connect(editor->language, "notify::selected", G_CALLBACK(language_changed), editor);
    tio_adaptive_window_clamp_min(GTK_WINDOW(editor->window));
    gtk_window_present(GTK_WINDOW(editor->window)); return editor->window;
}
