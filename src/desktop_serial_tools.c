/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"

typedef struct { GWeakRef window; guint64 tab_id; } CaptureRequest;

typedef struct { GWeakRef window; guint64 tab_id; gboolean receive; } TransferRequest;

typedef struct { TioApp *app; GtkTextView *text; GtkLabel *status; } HighlightEditor;

static gboolean line_command_prompt(gpointer data)
{
    TioTab *tab = data;
    glong column, row;
    vte_terminal_get_cursor_position(tab->terminal, &column, &row);
#if VTE_CHECK_VERSION(0, 78, 0)
    g_autofree gchar *text = vte_terminal_get_text_range_format(tab->terminal,
        VTE_FORMAT_TEXT, MAX(0, row - 1), 0, row, column, NULL);
#else
    g_autofree gchar *text = vte_terminal_get_text_range(tab->terminal,
        MAX(0, row - 1), 0, row, column, NULL, NULL, NULL);
#endif
    if (text && strstr(text, "Enter file name:")) {
        g_autofree gchar *response = g_strconcat(tab->line_command_path, "\r", NULL);
        send_bytes(tab, response, strlen(response));
        g_clear_pointer(&tab->line_command_path, g_free);
        tab->line_command_timer = 0;
        set_status(tab, _("Line command submitted; inspect tio response"));
        return G_SOURCE_REMOVE;
    }
    if (++tab->line_command_attempts >= 100 || tab->child_pid <= 0) {
        g_clear_pointer(&tab->line_command_path, g_free);
        tab->line_command_timer = 0;
        set_status(tab, _("Could not recognize tio prompt; disconnect to cancel the command"));
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

void on_line_control(GtkButton *button, gpointer data)
{
    TioTab *tab = data;
    if (tab->child_pid <= 0) { set_status(tab, _("Connect before controlling serial lines")); return; }
    if (tio_transfer_active(tab->transfer) || tab->line_command_timer || tio_sequence_runner_active(tab->sequence_runner) ||
        tab->quick_send_timer || (tab->raw && tab->raw->sending)) {
        set_status(tab, _("Stop pending sends before controlling serial lines"));
        return;
    }
    const char *action = g_object_get_data(G_OBJECT(button), "line-action");
    if (g_str_equal(action, "break")) { send_bytes(tab, "\x14" "b", 2); return; }
    if (g_str_equal(action, "dtr-pulse")) { send_bytes(tab, "\x14" "p0", 3); return; }
    if (g_str_equal(action, "rts-pulse")) { send_bytes(tab, "\x14" "p1", 3); return; }
    guint line = g_str_has_prefix(action, "dtr") ? 0u : 1u;
    gboolean high = g_str_has_suffix(action, "high");
    g_autofree gchar *script = tio_line_script(line, high);
    g_autofree gchar *directory = g_build_filename(g_get_user_runtime_dir(), "tio-gui", NULL);
    if (g_mkdir_with_parents(directory, 0700) != 0) {
        set_status(tab, _("Could not create runtime directory")); return;
    }
    g_autofree gchar *path = g_build_filename(directory, "line-XXXXXX.lua", NULL);
    /* mkstemp requires the random suffix at the end. tio does not need .lua. */
    path[strlen(path) - 4] = '\0';
    if (strpbrk(path, "\r\n") || strlen(path) >= 4000) {
        set_status(tab, _("Runtime path cannot be used in a tio command")); return;
    }
    int fd = g_mkstemp(path);
    if (fd < 0) { set_status(tab, _("Could not create line command")); return; }
    close(fd);
    g_autoptr(GError) error = NULL;
    if (!g_file_set_contents(path, script, -1, &error)) {
        g_unlink(path); set_status(tab, error->message); return;
    }
    if (!tab->line_script_paths) tab->line_script_paths = g_ptr_array_new_with_free_func(g_free);
    /* These tiny files remain until disconnect so tio can open them after its prompt. */
    if (tab->line_script_paths->len >= 1024) {
        g_unlink(path); set_status(tab, _("Reconnect before issuing more line commands")); return;
    }
    g_ptr_array_add(tab->line_script_paths, g_strdup(path));
    tab->line_command_path = g_steal_pointer(&path);
    tab->line_command_attempts = 0;
    send_bytes(tab, "\x14" "r", 2);
    tab->line_command_timer = g_timeout_add(50, line_command_prompt, tab);
}

/* ----------------------------------------------------- custom highlighting */
static void highlight_rules_save(GtkButton *button, gpointer data)
{
    (void)button; HighlightEditor *editor = data;
    GtkTextIter begin, end;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(editor->text);
    gtk_text_buffer_get_bounds(buffer, &begin, &end);
    g_autofree gchar *ini = gtk_text_buffer_get_text(buffer, &begin, &end, FALSE);
    g_autoptr(GError) error = NULL;
    for (guint i = 0; i < editor->app->tabs->len; ++i) {
        TioTab *tab = g_ptr_array_index(editor->app->tabs, i);
        if (!tio_highlighter_rules(tab->highlighter, ini, &error)) { gtk_label_set_text(editor->status, error->message); return; }
    }
    g_free(editor->app->settings.highlight_rules);
    editor->app->settings.highlight_rules = g_strdup(ini);
    if (!tio_settings_save(&editor->app->settings, &error)) gtk_label_set_text(editor->status, error->message);
    else gtk_label_set_text(editor->status, _("Saved for all sessions; applies to incoming lines"));
}
void on_open_replay(GtkButton *button, gpointer data)
{
    (void)button; TioApp *app = data; tio_analyzer_open_replay(GTK_WINDOW(app->window));
}

void on_modbus_rtu(GtkButton *button, gpointer data)
{
    (void)button; TioTab *tab = data;
    if (!tab->raw || !tab->observed_connected || tio_transfer_active(tab->transfer) || tab->line_command_timer ||
        tab->quick_send_timer || tab->raw->sending || tio_sequence_runner_active(tab->sequence_runner)) {
        set_status(tab, _("Connect and stop pending sends before using Modbus RTU")); return;
    }
    tio_modbus_window(GTK_WINDOW(tab->app->window), tab->socket_path);
}

void on_highlight_rules(GtkButton *button, gpointer data)
{
    (void)button; TioApp *app = data;
    GtkWidget *window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window), _("Custom highlight rules"));
    gtk_window_set_transient_for(GTK_WINDOW(window), GTK_WINDOW(app->window));
    gtk_window_set_destroy_with_parent(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), 650, 460);
    HighlightEditor *editor = g_new0(HighlightEditor, 1); editor->app = app;
    g_object_set_data_full(G_OBJECT(window), "highlight-editor", editor, g_free);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 12); gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 12); gtk_widget_set_margin_bottom(box, 12);
    gtk_window_set_child(GTK_WINDOW(window), box);
    GtkWidget *hint = gtk_label_new(_("Add up to 32 [rule:name] sections with pattern, color and optional bold=true. Rules are case-insensitive with bounded regex matching. Clear the text to reset. Included in configuration exports."));
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE); gtk_box_append(GTK_BOX(box), hint);
    editor->text = GTK_TEXT_VIEW(gtk_text_view_new());
    gtk_text_view_set_monospace(editor->text, TRUE);
    const char *text = app->settings.highlight_rules;
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(editor->text), text && *text ? text :
        "[rule:board-alert]\npattern=OVERCURRENT|WATCHDOG\ncolor=#ff6699\nbold=true\n", -1);
    GtkWidget *scroll = gtk_scrolled_window_new(); gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(editor->text));
    gtk_box_append(GTK_BOX(box), scroll);
    editor->status = GTK_LABEL(gtk_label_new("")); gtk_label_set_wrap(editor->status, TRUE);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(editor->status));
    GtkWidget *save = gtk_button_new_with_label(_("Validate and save"));
    g_signal_connect(save, "clicked", G_CALLBACK(highlight_rules_save), editor);
    gtk_box_append(GTK_BOX(box), save); gtk_window_present(GTK_WINDOW(window));
}

/* ----------------------------------------------------------- file transfer */
static gboolean transfer_tick(gpointer data)
{
    TioTab *tab = data;
    gtk_label_set_text(tab->transfer_status, tio_transfer_status(tab->transfer));
    if (tio_transfer_active(tab->transfer)) return G_SOURCE_CONTINUE;
    vte_terminal_set_input_enabled(tab->terminal, TRUE);
    tab->transfer_timer = 0;
    return G_SOURCE_REMOVE;
}
static void transfer_file_selected(GObject *source, GAsyncResult *result, gpointer data)
{
    TransferRequest *request = data;
    g_autoptr(GObject) window = g_weak_ref_get(&request->window);
    guint64 id = request->tab_id; gboolean receive = request->receive;
    g_weak_ref_clear(&request->window); g_free(request);
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = receive ? gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(source), result, &error)
                                  : gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    if (!window || !gtk_widget_get_visible(GTK_WIDGET(window)) || !file) return;
    TioApp *app = g_object_get_data(window, "tio-gui");
    TioTab *tab = NULL;
    for (guint i = 0; app && i < app->tabs->len; ++i) {
        TioTab *candidate = g_ptr_array_index(app->tabs, i);
        if (candidate->id == id) { tab = candidate; break; }
    }
    if (!tab) return;
    if (!tab->raw || !tab->observed_connected || tio_transfer_active(tab->transfer) ||
        tab->line_command_timer || tab->quick_send_timer || tab->raw->sending || tio_sequence_runner_active(tab->sequence_runner)) {
        set_status(tab, _("Connect and stop pending sends before transferring files")); return;
    }
    g_autofree gchar *path = g_file_get_path(file);
    g_clear_pointer(&tab->transfer, tio_transfer_free);
    tab->transfer = tio_transfer_start(tab->socket_path, path,
        gtk_drop_down_get_selected(tab->transfer_protocol), receive,
        (guint)gtk_spin_button_get_value_as_int(tab->transfer_timeout), &error);
    if (!tab->transfer) { gtk_label_set_text(tab->transfer_status, error->message); return; }
    vte_terminal_set_input_enabled(tab->terminal, FALSE);
    if (tab->transfer_timer) g_source_remove(tab->transfer_timer);
    tab->transfer_timer = g_timeout_add(100, transfer_tick, tab);
    transfer_tick(tab);
    tio_log_model_command(tab->log_model, receive ? "Receive file transfer started" : "Send file transfer started", g_get_real_time());
}
static void transfer_choose(GtkButton *button, gpointer data)
{
    TioTab *tab = data;
    if (!tab->observed_connected) { set_status(tab, _("Connect before transferring files")); return; }
    TransferRequest *request = g_new0(TransferRequest, 1);
    request->tab_id = tab->id;
    request->receive = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "receive"));
    g_weak_ref_init(&request->window, tab->app->window);
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, request->receive ? _("Choose an empty receive directory") : _("Choose a file to send"));
    if (request->receive) gtk_file_dialog_select_folder(dialog, GTK_WINDOW(tab->app->window), NULL, transfer_file_selected, request);
    else gtk_file_dialog_open(dialog, GTK_WINDOW(tab->app->window), NULL, transfer_file_selected, request);
}
static void transfer_cancel_clicked(GtkButton *button, gpointer data)
{
    (void)button; TioTab *tab = data; tio_transfer_cancel(tab->transfer);
}
GtkWidget *transfer_controls_new(TioTab *tab)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    const char *protocols[] = {"XMODEM-CRC", "YMODEM", "ZMODEM", NULL};
    tab->transfer_protocol = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(protocols));
    tab->transfer_timeout = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(5, 86400, 5));
    gtk_spin_button_set_value(tab->transfer_timeout, 300);
    gtk_box_append(GTK_BOX(row), GTK_WIDGET(tab->transfer_protocol));
    gtk_box_append(GTK_BOX(row), gtk_label_new(_("Timeout (s)")));
    gtk_box_append(GTK_BOX(row), GTK_WIDGET(tab->transfer_timeout));
    const char *labels[] = {_("Send file…"), _("Receive files…"), _("Cancel transfer")};
    for (guint i = 0; i < 3; ++i) {
        GtkWidget *button = gtk_button_new_with_label(labels[i]);
        g_object_set_data(G_OBJECT(button), "receive", GINT_TO_POINTER(i == 1));
        g_signal_connect(button, "clicked", i == 2 ? G_CALLBACK(transfer_cancel_clicked) : G_CALLBACK(transfer_choose), tab);
        gtk_box_append(GTK_BOX(row), button);
    }
    gtk_box_append(GTK_BOX(box), row);
    tab->transfer_status = GTK_LABEL(gtk_label_new(_("Start the matching protocol on the peer. XMODEM receives as received.bin; its final block may contain padding.")));
    gtk_label_set_wrap(tab->transfer_status, TRUE);
    gtk_label_set_xalign(tab->transfer_status, 0);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(tab->transfer_status));
    return box;
}

/* -------------------------------------------------------------- recording */
static gboolean capture_ui_tick(gpointer data)
{
    TioTab *tab = data;
    const char *error = tio_capture_error(tab->capture);
    const char *path = tio_capture_path(tab->capture);
    const char *format = _("Recording: %s");
    if (tio_capture_finished(tab->capture)) format = _("Recording saved: %s");
    else if (!tio_capture_automatic_cleanup(tab->capture))
        format = _("Recording: %s (automatic cleanup unavailable in this directory; all parts are kept)");
    g_autofree gchar *message = error ? g_strdup_printf(_("Recording failed: %s"), error)
        : g_strdup_printf(format, path ? path : "");
    gtk_label_set_text(tab->capture_label, message);
    if (tio_capture_finished(tab->capture)) {
        gtk_button_set_label(tab->capture_button, _("Start recording…"));
        tab->capture_timer = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void capture_file_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    CaptureRequest *request = data;
    g_autoptr(GObject) window = g_weak_ref_get(&request->window);
    guint64 id = request->tab_id;
    g_weak_ref_clear(&request->window); g_free(request);
    g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error);
    if (!window || !gtk_widget_get_visible(GTK_WIDGET(window))) return;
    TioApp *app = g_object_get_data(window, "tio-gui");
    if (!app || !file) return;
    TioTab *tab = NULL;
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *candidate = g_ptr_array_index(app->tabs, i);
        if (candidate->id == id) { tab = candidate; break; }
    }
    if (!tab) return;
    if (tab->child_pid <= 0) { set_status(tab, _("Connect before starting a recording")); return; }
    if (tab->capture && !tio_capture_finished(tab->capture)) { set_status(tab, _("A recording is already active")); return; }
    g_autofree gchar *path = g_file_get_path(file);
    if (!path) { set_status(tab, _("Choose a local capture file")); return; }
    guint part = (guint)gtk_spin_button_get_value_as_int(tab->capture_part_spin);
    guint seconds = (guint)gtk_spin_button_get_value_as_int(tab->capture_time_spin);
    guint keep = (guint)gtk_spin_button_get_value_as_int(tab->capture_keep_spin);
    guint disk = (guint)gtk_spin_button_get_value_as_int(tab->capture_disk_spin);
    TioCapture *capture = tio_capture_new(path, (guint64)part * 1024 * 1024, seconds, keep,
        (guint64)disk * 1024 * 1024, tab->running_metadata, &error);
    if (!capture) { gtk_label_set_text(tab->capture_label, error->message); return; }
    g_clear_pointer(&tab->capture, tio_capture_unref);
    tab->capture = capture;
    tab->config.capture_part_mb = part; tab->config.capture_part_seconds = seconds;
    tab->config.capture_keep_files = keep; tab->config.capture_disk_mb = disk;
    const char *metadata = tab->running_metadata ? tab->running_metadata : "";
    tio_capture_record(capture, TIO_CAPTURE_PARAMETERS, (const guint8 *)metadata, strlen(metadata), g_get_real_time());
    if (tab->observed_device) tio_capture_record(capture, TIO_CAPTURE_CONNECT,
        (const guint8 *)tab->observed_device, strlen(tab->observed_device), g_get_real_time());
    gtk_button_set_label(tab->capture_button, _("Stop recording"));
    if (tab->capture_timer) g_source_remove(tab->capture_timer);
    tab->capture_timer = g_timeout_add(200, capture_ui_tick, tab);
}

static void on_capture_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    TioTab *tab = data;
    if (tab->capture && !tio_capture_finished(tab->capture)) {
        tio_capture_stop(tab->capture);
        gtk_button_set_label(tab->capture_button, _("Finishing recording…"));
        return;
    }
    if (tab->child_pid <= 0) { set_status(tab, _("Connect before starting a recording")); return; }
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autofree gchar *stamp = g_date_time_format(now, "%Y%m%d-%H%M%S");
    g_autofree gchar *name = g_strdup_printf("serial-%s.tiocap", stamp);
    gtk_file_dialog_set_initial_name(dialog, name);
    CaptureRequest *request = g_new0(CaptureRequest, 1);
    g_weak_ref_init(&request->window, tab->app->window); request->tab_id = tab->id;
    gtk_file_dialog_save(dialog, GTK_WINDOW(tab->app->window), NULL, capture_file_finished, request);
}

void on_terminal_commit(VteTerminal *terminal, const char *text, guint length, gpointer data)
{
    (void)terminal;
    TioTab *tab = data;
    if (tab->capture) tio_capture_record(tab->capture, TIO_CAPTURE_INPUT, (const guint8 *)text, length, g_get_real_time());
}

GtkWidget *capture_controls_new(TioTab *tab)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *limits = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    tab->capture_part_spin = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(1, 128, 1));
    tab->capture_time_spin = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(0, 86400, 60));
    tab->capture_keep_spin = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(1, 1000, 1));
    tab->capture_disk_spin = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(1, 1048576, 16));
    GtkSpinButton *spins[] = {tab->capture_part_spin, tab->capture_time_spin, tab->capture_keep_spin, tab->capture_disk_spin};
    const char *labels[] = {_("Part MiB"), _("Part seconds (0=off)"), _("Keep parts"), _("Disk MiB")};
    for (guint i = 0; i < 4; ++i) {
        gtk_box_append(GTK_BOX(limits), gtk_label_new(labels[i]));
        gtk_box_append(GTK_BOX(limits), GTK_WIDGET(spins[i]));
    }
    gtk_box_append(GTK_BOX(box), limits);
    tab->capture_button = GTK_BUTTON(gtk_button_new_with_label(_("Start recording…")));
    g_signal_connect(tab->capture_button, "clicked", G_CALLBACK(on_capture_clicked), tab);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(tab->capture_button));
    tab->capture_label = GTK_LABEL(gtk_label_new(_("Records exact RX/TX bytes, terminal input, connection events and serial parameters. Old closed parts expire at the configured limits.")));
    gtk_label_set_wrap(tab->capture_label, TRUE); gtk_label_set_selectable(tab->capture_label, TRUE);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(tab->capture_label));
    return box;
}

GtkWidget *reconnect_controls_new(TioTab *tab)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    tab->reconnect_check = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Automatic reconnect")));
    const char *strategies[] = {_("Same device"), _("Next new device"), _("Latest device"), NULL};
    tab->auto_connect_dropdown = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(strategies));
    gtk_box_append(GTK_BOX(row), GTK_WIDGET(tab->reconnect_check));
    gtk_box_append(GTK_BOX(row), GTK_WIDGET(tab->auto_connect_dropdown));
    gtk_box_append(GTK_BOX(box), row);
    tab->exclude_devices_entry = GTK_ENTRY(gtk_entry_new());
    tab->exclude_drivers_entry = GTK_ENTRY(gtk_entry_new());
    tab->exclude_tids_entry = GTK_ENTRY(gtk_entry_new());
    GtkEntry *entries[] = {tab->exclude_devices_entry, tab->exclude_drivers_entry, tab->exclude_tids_entry};
    const char *labels[] = {_("Exclude devices"), _("Exclude drivers"), _("Exclude topology IDs")};
    for (guint i = 0; i < 3; ++i) {
        row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_box_append(GTK_BOX(row), make_label(labels[i]));
        gtk_widget_set_hexpand(GTK_WIDGET(entries[i]), TRUE);
        gtk_entry_set_placeholder_text(entries[i], _("Comma-separated patterns; * and ? supported"));
        gtk_box_append(GTK_BOX(row), GTK_WIDGET(entries[i]));
        gtk_box_append(GTK_BOX(box), row);
    }
    row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    tab->connection_notify_check = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Desktop notifications")));
    tab->connection_sound_check = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Connection sound")));
    gtk_box_append(GTK_BOX(row), GTK_WIDGET(tab->connection_notify_check));
    gtk_box_append(GTK_BOX(row), GTK_WIDGET(tab->connection_sound_check));
    gtk_box_append(GTK_BOX(box), row);
    GtkWidget *hint = gtk_label_new(_("Strategy changes apply on the next connection. New/latest lets tio choose a port. Reconnect counts reflect observed transitions."));
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
    gtk_box_append(GTK_BOX(box), hint);
    return box;
}

GtkWidget *line_controls_new(TioTab *tab)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *defaults = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    const char *states[] = {_("Unchanged"), _("Low"), _("High"), NULL};
    tab->dtr_default = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(states));
    tab->rts_default = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(states));
    tab->line_pulse_spin = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(1, 10000, 10));
    gtk_box_append(GTK_BOX(defaults), make_label(_("DTR on connect")));
    gtk_box_append(GTK_BOX(defaults), GTK_WIDGET(tab->dtr_default));
    gtk_box_append(GTK_BOX(defaults), make_label(_("RTS on connect")));
    gtk_box_append(GTK_BOX(defaults), GTK_WIDGET(tab->rts_default));
    gtk_box_append(GTK_BOX(defaults), make_label(_("Pulse (ms)")));
    gtk_box_append(GTK_BOX(defaults), GTK_WIDGET(tab->line_pulse_spin));
    gtk_box_append(GTK_BOX(box), defaults);
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    const char *names[] = {_("Send Break"), _("DTR Low"), _("DTR High"), _("DTR Pulse"),
                           _("RTS Low"), _("RTS High"), _("RTS Pulse")};
    const char *ids[] = {"break", "dtr-low", "dtr-high", "dtr-pulse", "rts-low", "rts-high", "rts-pulse"};
    for (guint i = 0; i < G_N_ELEMENTS(ids); ++i) {
        GtkWidget *button = gtk_button_new_with_label(names[i]);
        g_object_set_data(G_OBJECT(button), "line-action", (gpointer)ids[i]);
        g_signal_connect(button, "clicked", G_CALLBACK(on_line_control), tab);
        gtk_box_append(GTK_BOX(actions), button);
    }
    gtk_box_append(GTK_BOX(box), actions);
    GtkWidget *rs485 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    tab->rs485_check = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("RS-485")));
    tab->rs485_entry = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(tab->rs485_entry, "RTS_ON_SEND=1,RTS_AFTER_SEND=0,RX_DURING_TX");
    gtk_widget_set_hexpand(GTK_WIDGET(tab->rs485_entry), TRUE);
    gtk_box_append(GTK_BOX(rs485), GTK_WIDGET(tab->rs485_check));
    gtk_box_append(GTK_BOX(rs485), GTK_WIDGET(tab->rs485_entry));
    gtk_box_append(GTK_BOX(box), rs485);
    GtkWidget *hint = gtk_label_new(_("Defaults, pulse duration and RS-485 apply on the next connection. Hardware support varies by adapter."));
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
    gtk_box_append(GTK_BOX(box), hint);
    return box;
}

/* ---------------------------------------------------------------- logging */

void on_log_toggled(GtkCheckButton *button, gpointer user_data)
{
    TioTab *tab = user_data;
    gboolean enabled = gtk_check_button_get_active(button);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->log_directory_entry), enabled);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->choose_log_directory_button), enabled);
    if (enabled) {
        gtk_check_button_set_active(tab->timestamp_check, TRUE);
    }
    update_session_label(tab);
}

void on_open_log_directory(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioTab *tab = user_data;

    const char *directory = gtk_editable_get_text(GTK_EDITABLE(tab->log_directory_entry));
    if (directory[0] == '\0') {
        set_status(tab, _("Choose a log directory first"));
        return;
    }
    if (g_mkdir_with_parents(directory, 0750) == -1) {
        g_autofree gchar *message =
            g_strdup_printf(_("Could not create log directory: %s"), g_strerror(errno));
        set_status(tab, message);
        return;
    }

    g_autoptr(GFile) file = g_file_new_for_path(directory);
    g_autoptr(GtkFileLauncher) launcher = gtk_file_launcher_new(file);
    gtk_file_launcher_launch(launcher, GTK_WINDOW(tab->app->window), NULL, NULL, NULL);
}

/* -------------------------------------------------------------- shortcuts */
