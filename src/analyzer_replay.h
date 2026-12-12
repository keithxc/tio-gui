/* SPDX-License-Identifier: GPL-3.0-only */
/* Private implementation included only by analyzer.c. */
/* Recordings are loaded off the GTK thread and replayed only into a fresh model. */
typedef struct { GWeakRef window; gchar *path; guint serial; Analyzer *view; } ReplayLoad;
static void replay_event(TioCaptureKind kind, const guint8 *bytes, gsize length, gint64 time, gpointer data)
{
    Analyzer *view = data;
    const char *names[] = {"RX", "TX", "CONNECT", "DISCONNECT", "PARAMETERS", "INPUT", "LINES"};
    g_autoptr(GString) preview = g_string_new(NULL);
    g_string_append_printf(preview, "%s · %" G_GINT64_FORMAT " µs · %zu bytes",
        names[kind], time, length);
    for (gsize i = 0; i < MIN(length, 64u); ++i)
        g_string_append_printf(preview, "%s%02X", i ? " " : "\n", bytes[i]);
    if (length > 64) g_string_append(preview, " …");
    gtk_label_set_text(view->replay_event_status, preview->str);
    if (kind == TIO_CAPTURE_RX || kind == TIO_CAPTURE_TX)
        tio_analyzer_record_frame(view->window, kind == TIO_CAPTURE_RX, bytes, length, time);
    if (kind == TIO_CAPTURE_RX && !gtk_check_button_get_active(view->replay_hex)) {
        tio_log_model_feed(view->model, bytes, length, time);
        return;
    }
    if (kind == TIO_CAPTURE_RX || kind == TIO_CAPTURE_TX || kind == TIO_CAPTURE_INPUT) {
        g_autoptr(GString) text = g_string_new(kind == TIO_CAPTURE_RX ? "RX " : kind == TIO_CAPTURE_TX ? "TX " : "INPUT ");
        for (gsize i = 0; i < MIN(length, 1024u); ++i) g_string_append_printf(text, "%02X ", bytes[i]);
        if (length > 1024) g_string_append_printf(text, "… (%zu bytes total)", length);
        if (kind == TIO_CAPTURE_RX) {
            g_string_append_c(text, '\n');
            tio_log_model_feed(view->model, (const guint8 *)text->str, text->len, time);
        } else tio_log_model_command(view->model, text->str, time);
    } else {
        const char *prefix = kind == TIO_CAPTURE_CONNECT ? "CONNECTED " : kind == TIO_CAPTURE_DISCONNECT ? "DISCONNECTED " : kind == TIO_CAPTURE_LINES ? "LINES (driver state) " : "PARAMETERS ";
        g_autofree gchar *valid = length ? g_utf8_make_valid((const char *)bytes, (gssize)length) : g_strdup("");
        g_autofree gchar *text = g_strconcat(prefix, valid, NULL);
        tio_log_model_command(view->model, text, time);
    }
}
static void replay_load_free(gpointer data)
{
    ReplayLoad *load = data; g_weak_ref_clear(&load->window); g_free(load->path); g_free(load);
}
static void replay_load_worker(GTask *task, gpointer source, gpointer task_data, GCancellable *cancellable)
{
    (void)source; (void)cancellable;
    ReplayLoad *load = task_data;
    g_autoptr(GError) error = NULL;
    TioReplay *replay = tio_replay_load(load->path, replay_event, load->view, &error);
    if (!replay) g_task_return_error(task, g_steal_pointer(&error));
    else g_task_return_pointer(task, replay, (GDestroyNotify)tio_replay_free);
}
static void replay_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; (void)data;
    ReplayLoad *load = g_task_get_task_data(G_TASK(result));
    g_autoptr(GObject) window = g_weak_ref_get(&load->window);
    g_autoptr(GError) error = NULL;
    TioReplay *replay = g_task_propagate_pointer(G_TASK(result), &error);
    if (!window || !gtk_widget_get_visible(GTK_WIDGET(window))) { tio_replay_free(replay); return; }
    Analyzer *view = g_object_get_data(window, "analyzer");
    if (load->serial != view->load_serial) { tio_replay_free(replay); return; }
    view->replay_status_locked = !replay;
    if (!replay) { gtk_label_set_text(view->replay_status, error->message); return; }
    tio_replay_free(view->replay); view->replay = replay;
    binary_clear(view);
    tio_log_model_clear(view->model); view->rebuild = TRUE;
    gtk_label_set_text(view->replay_event_status, _("Read-only event preview"));
    g_array_set_size(view->ids, 0);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(view->list), "", 0);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(view->details)))) gtk_box_remove(view->details, child);
    tio_replay_speed(replay, gtk_spin_button_get_value(view->replay_speed));
    tio_replay_pause(replay, gtk_check_button_get_active(view->replay_pause));
    gtk_label_set_text(view->replay_status, _("Loaded; uncheck Pause replay to play"));
}
static void replay_load_path(Analyzer *view, const char *path)
{
    ReplayLoad *load = g_new0(ReplayLoad, 1);
    g_weak_ref_init(&load->window, view->window); load->path = g_strdup(path);
    load->serial = ++view->load_serial; load->view = view;
    view->replay_status_locked = TRUE;
    tio_replay_pause(view->replay, TRUE);
    gtk_check_button_set_active(view->replay_pause, TRUE);
    gtk_label_set_text(view->replay_status, _("Loading recording…"));
    g_autoptr(GTask) task = g_task_new(NULL, NULL, replay_loaded, NULL);
    g_task_set_task_data(task, load, replay_load_free);
    g_task_run_in_thread(task, replay_load_worker);
}
static void replay_file_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    GWeakRef *weak = data;
    g_autoptr(GObject) window = g_weak_ref_get(weak);
    g_weak_ref_clear(weak); g_free(weak);
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    if (!window || !gtk_widget_get_visible(GTK_WIDGET(window)) || !file) return;
    Analyzer *view = g_object_get_data(window, "analyzer");
    g_autofree gchar *path = g_file_get_path(file);
    if (!path) { gtk_label_set_text(view->replay_status, _("Choose a local recording")); return; }
    replay_load_path(view, path);
}
static void choose_replay(Analyzer *view)
{
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, _("Open recording or retained part"));
    GWeakRef *weak = g_new0(GWeakRef, 1); g_weak_ref_init(weak, view->window);
    gtk_file_dialog_open(dialog, GTK_WINDOW(view->window), NULL, replay_file_finished, weak);
}
static void open_replay(GtkButton *button, gpointer data)
{
    (void)button;
    Analyzer *view = data;
    if (view->owns_model) choose_replay(view);
    else {
        GtkWindow *parent = gtk_window_get_transient_for(GTK_WINDOW(view->window));
        tio_analyzer_open_replay(parent ? parent : GTK_WINDOW(view->window));
    }
}
static void replay_controls_changed(GtkWidget *widget, gpointer data)
{
    (void)widget;
    Analyzer *view = data;
    if (!view->replay) return;
    tio_replay_pause(view->replay, gtk_check_button_get_active(view->replay_pause));
    tio_replay_speed(view->replay, gtk_spin_button_get_value(view->replay_speed));
}

static void replay_step_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    Analyzer *view = data;
    gtk_check_button_set_active(view->replay_pause, TRUE);
    if (view->replay) tio_replay_step(view->replay);
    view->rebuild = TRUE;
}
static void replay_preset_clicked(GtkButton *button, gpointer data)
{
    Analyzer *view = data;
    gtk_spin_button_set_value(view->replay_speed,
        GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "speed")));
}
static void replay_buttons(Analyzer *view, GtkWidget *playback)
{
    const char *labels[] = {"Step", "1×", "5×"};
    for (guint i = 0; i < G_N_ELEMENTS(labels); ++i) {
        GtkWidget *button = gtk_button_new_with_label(_(labels[i]));
        if (i == 0) g_signal_connect(button, "clicked", G_CALLBACK(replay_step_clicked), view);
        else {
            g_object_set_data(G_OBJECT(button), "speed", GINT_TO_POINTER(i == 1 ? 1 : 5));
            g_signal_connect(button, "clicked", G_CALLBACK(replay_preset_clicked), view);
        }
        tio_adaptive_wrap_box_append(playback, button);
    }
}
