/* SPDX-License-Identifier: GPL-3.0-only */
#include "win_bench.h"
#include "capture.h"
#include "session_request.h"

typedef struct {
    guint refs;
    GWeakRef window;
    GtkTextBuffer *buffer;
    TioReplay *replay;
    gchar *path;
    gboolean closed;
} ReplayView;
static ReplayView *view_ref(ReplayView *view) { ++view->refs; return view; }
static void view_unref(gpointer data)
{
    ReplayView *view = data;
    if (--view->refs) return;
    tio_replay_free(view->replay);
    g_weak_ref_clear(&view->window); g_object_unref(view->buffer);
    g_free(view->path); g_free(view);
}
static void append_text(ReplayView *view, const char *text)
{
    GtkTextIter end; gtk_text_buffer_get_end_iter(view->buffer, &end);
    gtk_text_buffer_insert(view->buffer, &end, text, -1);
    /* Keep the offline view bounded independently of capture loader limits. */
    gint lines = gtk_text_buffer_get_line_count(view->buffer);
    if (lines > 3000) {
        GtkTextIter start, cut;
        gtk_text_buffer_get_start_iter(view->buffer, &start);
        gtk_text_buffer_get_iter_at_line(view->buffer, &cut, lines - 2500);
        gtk_text_buffer_delete(view->buffer, &start, &cut);
    }
}
static void replay_event(TioCaptureKind kind, const guint8 *data, gsize length, gint64 stamp, gpointer user)
{
    ReplayView *view = user;
    if (view->closed) return;
    /* Every event is rendered as bounded hex, including binary RX and TX.
     * This view deliberately has no tab, serial handle or send callback. */
    const char *names[] = {"RX", "TX", "CONNECT", "DISCONNECT", "PARAMETERS", "INPUT", "LINES"};
    GString *text = g_string_new(NULL);
    g_string_append_printf(text, "%10.3f ms  %s  (%" G_GSIZE_FORMAT " bytes)\n",
        (double)stamp / 1000., kind <= TIO_CAPTURE_LINES ? names[kind] : "EVENT", length);
    gsize shown = MIN(length, (gsize)2048);
    for (gsize i = 0; i < shown; ++i) {
        g_string_append_printf(text, "%02X%c", data[i], i % 32 == 31 ? '\n' : ' ');
    }
    if (shown % 32) g_string_append_c(text, '\n');
    if (shown < length) g_string_append(text, "…\n");
    append_text(view, text->str); g_string_free(text, TRUE);
}
static void load_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source; (void)cancel; ReplayView *view = data;
    g_autoptr(GError) error = NULL;
    TioReplay *replay = tio_replay_load(view->path, replay_event, view, &error);
    if (replay) g_task_return_pointer(task, replay, (GDestroyNotify)tio_replay_free);
    else g_task_return_error(task, g_steal_pointer(&error));
}
static void loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; ReplayView *view = data;
    g_autoptr(GError) error = NULL;
    TioReplay *replay = g_task_propagate_pointer(G_TASK(result), &error);
    g_autoptr(GtkWindow) window = g_weak_ref_get(&view->window);
    if (!window || view->closed || !gtk_window_get_child(window)) tio_replay_free(replay);
    else if (!replay) append_text(view, error ? error->message : _("Could not load capture"));
    else {
        view->replay = replay;
        g_autofree gchar *message = g_strdup_printf(_("Loaded %u events. Press Play or Step.\n"), tio_replay_count(replay));
        append_text(view, message);
    }
    view_unref(view);
}
static void play(GtkButton *button, gpointer data)
{ (void)button; ReplayView *view = data; if (view->replay) tio_replay_pause(view->replay, FALSE); }
static void pause_replay(GtkButton *button, gpointer data)
{ (void)button; ReplayView *view = data; if (view->replay) tio_replay_pause(view->replay, TRUE); }
static void step(GtkButton *button, gpointer data)
{ (void)button; ReplayView *view = data; if (view->replay) (void)tio_replay_step(view->replay); }
static void speed(GtkButton *button, gpointer data)
{
    ReplayView *view = data;
    if (view->replay) tio_replay_speed(view->replay, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "speed")));
}
static gboolean closed(GtkWindow *window, gpointer data)
{
    (void)window; ReplayView *view = data; view->closed = TRUE;
    g_clear_pointer(&view->replay, tio_replay_free); return FALSE;
}
static void open_view(Tab *tab, const char *path)
{
    ReplayView *view = g_new0(ReplayView, 1); view->refs = 1; view->path = g_strdup(path);
    GtkWindow *window = GTK_WINDOW(gtk_window_new()); g_weak_ref_init(&view->window, window);
    gtk_window_set_title(window, _("Capture replay — read only"));
    gtk_window_set_default_size(window, 700, 460);
    gtk_window_set_transient_for(window, tab->app->window); gtk_window_set_destroy_with_parent(window, TRUE);
    g_object_set_data_full(G_OBJECT(window), "replay-view", view, view_unref);
    g_signal_connect(window, "close-request", G_CALLBACK(closed), view);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6); tio_ui_margins(root, 8);
    gtk_window_set_child(window, root);
    GtkWidget *bar = tio_adaptive_bar_new(4); append(root, bar);
    const char *labels[] = {_("Play"), _("Pause"), _("Step"), "1×", "5×"};
    GCallback callbacks[] = {G_CALLBACK(play), G_CALLBACK(pause_replay), G_CALLBACK(step), G_CALLBACK(speed), G_CALLBACK(speed)};
    for (guint i = 0; i < G_N_ELEMENTS(labels); ++i) {
        GtkWidget *button = gtk_button_new_with_label(labels[i]);
        g_object_set_data(G_OBJECT(button), "speed", GINT_TO_POINTER(i == 4 ? 5 : 1));
        g_signal_connect(button, "clicked", callbacks[i], view); tio_adaptive_bar_append(bar, button, 80);
    }
    GtkWidget *text_view = gtk_text_view_new(); gtk_text_view_set_editable(GTK_TEXT_VIEW(text_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(text_view), FALSE); gtk_text_view_set_monospace(GTK_TEXT_VIEW(text_view), TRUE);
    view->buffer = g_object_ref(gtk_text_view_get_buffer(GTK_TEXT_VIEW(text_view)));
    GtkWidget *scroll = gtk_scrolled_window_new(); gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), text_view); append(root, scroll);
    append_text(view, _("Loading capture…\n"));
    tio_adaptive_window_clamp_min(window); gtk_window_present(window);
    GTask *task = g_task_new(NULL, NULL, loaded, view_ref(view));
    g_task_set_task_data(task, view, NULL); /* The completion owns a view reference. */
    g_task_run_in_thread(task, load_worker); g_object_unref(task);
}
static void chosen(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(TioSessionRequest) request = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    Tab *tab = g_object_get_data(G_OBJECT(request->page), "tab");
    if (!tab || tab->closing || tab->app->closing) return;
    g_object_set_data(G_OBJECT(tab->page), "win-replay-picker", NULL);
    if (!file) {
        if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
            !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) set_status(tab, error->message);
        return;
    }
    g_autofree gchar *path = g_file_get_path(file);
    if (path) open_view(tab, path); else set_status(tab, _("Choose a local capture file"));
}
void win_bench_replay_open(Tab *tab)
{
    if (g_object_get_data(G_OBJECT(tab->page), "win-replay-picker")) return;
    g_object_set_data(G_OBJECT(tab->page), "win-replay-picker", GINT_TO_POINTER(1));
    GtkFileDialog *dialog = gtk_file_dialog_new(); gtk_file_dialog_set_title(dialog, _("Open capture replay"));
    GtkFileFilter *filter = gtk_file_filter_new(); gtk_file_filter_set_name(filter, "tio-gui capture (*.tio-cap*)");
    gtk_file_filter_add_pattern(filter, "*.tio-cap*"); gtk_file_dialog_set_default_filter(dialog, filter); g_object_unref(filter);
    gtk_file_dialog_open(dialog, tab->app->window, tab->dialogs, chosen,
        tio_session_request_new(tab->page, tab->connection_generation)); g_object_unref(dialog);
}
