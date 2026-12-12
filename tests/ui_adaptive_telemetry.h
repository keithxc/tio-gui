/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
/* Shared production-window scenarios; included after the common fixture. */
#include "capture.h"
#include "serial_plotter_private.h"
#include <math.h>

typedef void (*MatrixReceive)(gpointer workspace, const char *bytes);

static void matrix_reveal_control(GtkWidget *control)
{
    matrix_mapped(control);
    for (GtkWidget *p = gtk_widget_get_parent(control); p; p = gtk_widget_get_parent(p)) {
        if (!GTK_IS_SCROLLED_WINDOW(p)) continue;
        GtkWidget *viewport = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(p));
        g_assert_true(GTK_IS_VIEWPORT(viewport));
        GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p));
        const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
        graphene_rect_t bounds;
        do {
            matrix_spin(5);
            g_assert_true(gtk_widget_compute_bounds(control, viewport, &bounds));
            double height = gtk_widget_get_height(viewport);
            if (bounds.origin.y >= -.5 && bounds.origin.y + bounds.size.height <= height + .5) break;
            /* The adjustment can change before the next allocation. Target
             * an absolute content position so retries cannot compound it. */
            GtkWidget *content = gtk_viewport_get_child(GTK_VIEWPORT(viewport));
            graphene_rect_t in_content;
            g_assert_true(gtk_widget_compute_bounds(control, content, &in_content));
            gtk_adjustment_set_value(a, in_content.origin.y + (in_content.size.height - height) / 2);
        } while (g_get_monotonic_time() < deadline);
        g_assert_cmpfloat(bounds.origin.y, >=, -.5);
        g_assert_cmpfloat(bounds.origin.y + bounds.size.height, <=, gtk_widget_get_height(viewport) + .5);
    }
}

static void matrix_transfer_modes(GtkWidget *root, GtkDropDown *protocol,
                                  MatrixInspect inspect, gpointer data)
{
    const guint modes[] = {0, 3, 4};
    guint previous = gtk_drop_down_get_selected(protocol);
    g_assert_cmpuint(g_list_model_get_n_items(gtk_drop_down_get_model(protocol)), >=, 5);
    for (guint i = 0; i < G_N_ELEMENTS(modes); ++i) {
        gtk_drop_down_set_selected(protocol, modes[i]);
        matrix_reveal_control(GTK_WIDGET(protocol));
        g_assert_cmpuint(gtk_drop_down_get_selected(protocol), ==, modes[i]);
        g_autofree char *state = g_strdup_printf("advanced-transfer-mode-%u", modes[i]);
        matrix_inspect(root, state, inspect, data);
    }
    gtk_drop_down_set_selected(protocol, previous);
}

static void matrix_recording_controls(GtkWidget *root, GtkSpinButton **spins,
                                      MatrixInspect inspect, gpointer data)
{
    const double values[] = {128, 86400, 1000, 1048576};
    double previous[G_N_ELEMENTS(values)];
    for (guint i = 0; i < G_N_ELEMENTS(values); ++i) {
        previous[i] = gtk_spin_button_get_value(spins[i]);
        gtk_spin_button_set_value(spins[i], values[i]);
        matrix_reveal_control(GTK_WIDGET(spins[i]));
        g_assert_cmpfloat(gtk_spin_button_get_value(spins[i]), ==, values[i]);
        g_autofree char *state = g_strdup_printf("advanced-recording-limit-%u", i);
        matrix_inspect(root, state, inspect, data);
    }
    matrix_inspect(root, "advanced-recording-limits", inspect, data);
    for (guint i = 0; i < G_N_ELEMENTS(values); ++i)
        gtk_spin_button_set_value(spins[i], previous[i]);
}

static GtkWidget *matrix_plotter_open(GtkWidget *analyzer)
{
    GtkWidget *button = matrix_find(analyzer, "Telemetry Plotter…", FALSE);
    g_assert_true(GTK_IS_BUTTON(button));
    matrix_reveal_control(button);
    matrix_click(button);
    return matrix_transient(GTK_WINDOW(analyzer), "tio-serial-plotter-view");
}

static TioPlotterView *matrix_plotter_view(GtkWidget *window)
{
    TioPlotterView *view = g_object_get_data(G_OBJECT(window), "tio-serial-plotter-view");
    g_assert_nonnull(view);
    g_assert_true(GTK_IS_DRAWING_AREA(view->plot));
    matrix_mapped(view->plot);
    return view;
}

static void matrix_wait_plotter_refresh(TioPlotterView *view)
{
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (view->dirty && g_get_monotonic_time() < deadline) matrix_spin(2);
    g_assert_false(view->dirty);
}

static void matrix_plotter_overflow(GtkWidget *root, const char *phase, guint *index,
                                    MatrixInspect inspect, gpointer data)
{
    if (!gtk_widget_get_mapped(root) || GTK_IS_POPOVER(root)) return;
    if (GTK_IS_MENU_BUTTON(root) && gtk_widget_has_css_class(root, "tio-overflow")) {
        GtkWidget *popup = matrix_open_menu(root);
        g_autofree char *state = g_strdup_printf("telemetry-plotter-%s-overflow-%u", phase, ++*index);
        matrix_inspect(popup, state, inspect, data);
        matrix_close_popup(popup);
        return;
    }
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c))
        matrix_plotter_overflow(c, phase, index, inspect, data);
}

static void matrix_capture_finish(TioCapture *capture)
{
    tio_capture_stop(capture);
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (!tio_capture_finished(capture) && g_get_monotonic_time() < deadline) matrix_spin(2);
    g_assert_true(tio_capture_finished(capture));
    g_assert_null(tio_capture_error(capture));
}

static char *matrix_waveform(gpointer workspace, MatrixReceive receive)
{
    g_autoptr(GString) all = g_string_new(NULL);
    /* Three thermal signals in degrees C, with distinct periods and offsets.
     * Small batches exercise real asynchronous RX and give time-axis samples
     * distinct arrival times. ASCII conversion is independent of the locale. */
    for (guint batch = 0; batch < 16; ++batch) {
        g_autoptr(GString) bytes = g_string_new(NULL);
        for (guint i = batch * 8; i < (batch + 1) * 8; ++i) {
            double phase = i * .15;
            char setpoint[G_ASCII_DTOSTR_BUF_SIZE], probe[G_ASCII_DTOSTR_BUF_SIZE], casing[G_ASCII_DTOSTR_BUF_SIZE];
            g_ascii_formatd(setpoint, sizeof setpoint, "%.3f", 25 + 2.4 * sin(phase));
            g_ascii_formatd(probe, sizeof probe, "%.3f", 24 + 1.8 * sin(phase * .64 + .8));
            g_ascii_formatd(casing, sizeof casing, "%.3f", 26 + .9 * cos(phase * .43));
            g_string_append_printf(bytes, "setpoint=%s probe=%s case=%s\r\n", setpoint, probe, casing);
        }
        g_string_append_len(all, bytes->str, bytes->len);
        receive(workspace, bytes->str);
        matrix_spin(5);
    }
    return g_string_free(g_steal_pointer(&all), FALSE);
}

typedef struct {
    GString *rx;
    guint leading_metadata;
    char first_hex[24];
} MatrixRecording;

static void matrix_capture_rx(TioCaptureKind kind, const guint8 *bytes, gsize length,
                              gint64 time, gpointer data)
{
    (void)time;
    MatrixRecording *recording = data;
    if (kind == TIO_CAPTURE_LINES || kind == TIO_CAPTURE_PARAMETERS) {
        g_assert_cmpuint(length, >, 0);
        g_assert_true(g_utf8_validate((const char *)bytes, length, NULL));
        if (!recording->rx->len) ++recording->leading_metadata;
        return;
    }
    g_assert_cmpuint(kind, ==, TIO_CAPTURE_RX);
    g_assert_cmpuint(length, >, 0);
    if (!recording->rx->len) {
        for (gsize i = 0; i < MIN(length, 8u); ++i)
            g_snprintf(recording->first_hex + 3 * i, sizeof recording->first_hex - 3 * i,
                       i + 1 < MIN(length, 8u) ? "%02X " : "%02X", bytes[i]);
    }
    g_string_append_len(recording->rx, (const char *)bytes, length);
}

static gboolean matrix_replay_text(GtkWidget *root, const char *needle)
{
    if (GTK_IS_TEXT_VIEW(root)) {
        g_assert_false(gtk_text_view_get_editable(GTK_TEXT_VIEW(root)));
        if (matrix_buffer_contains(GTK_TEXT_VIEW(root), needle)) return TRUE;
    }
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c))
        if (matrix_replay_text(c, needle)) return TRUE;
    return FALSE;
}

static void matrix_offline_replay(GtkWindow *parent, const char *path, guint count,
                                  const MatrixRecording *recording, MatrixInspect inspect, gpointer data)
{
    GtkWidget *replay = tio_analyzer_open_replay_file(parent, path);
    g_assert_true(GTK_IS_WINDOW(replay));
    g_assert_cmpstr(gtk_window_get_title(GTK_WINDOW(replay)), ==, _("Recording playback"));
    GtkWidget *pause = matrix_find(replay, "Pause replay", FALSE);
    GtkWidget *hex = matrix_find(replay, "RX as HEX", FALSE);
    GtkWidget *preview = matrix_find(replay, "Read-only event preview", FALSE);
    g_assert_true(GTK_IS_CHECK_BUTTON(pause)); g_assert_true(GTK_IS_CHECK_BUTTON(hex));
    g_assert_true(GTK_IS_LABEL(preview));
    g_assert_true(gtk_label_get_selectable(GTK_LABEL(preview)));
    g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(pause)));
    matrix_reveal_control(pause);
    matrix_reveal_control(hex);
    g_autofree char *ready = g_strdup_printf(_("Replay: %u/%u events"), 0, count);
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (!matrix_find(replay, "Loaded; uncheck Pause replay to play", FALSE) &&
           !matrix_find(replay, ready, FALSE) && g_get_monotonic_time() < deadline) matrix_spin(2);
    g_assert_true(matrix_find(replay, "Loaded; uncheck Pause replay to play", FALSE) ||
                  matrix_find(replay, ready, FALSE));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(hex), TRUE);
    GtkWidget *step = matrix_find(replay, "Step", FALSE);
    for (guint i = 0; i <= recording->leading_metadata; ++i) matrix_click(step);
    deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    while (!matrix_replay_text(replay, recording->first_hex) &&
           g_get_monotonic_time() < deadline) matrix_spin(5);
    g_assert_true(matrix_replay_text(replay, recording->first_hex));
    g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(preview)), recording->first_hex));
    matrix_reveal_control(preview);
    matrix_dialog(replay, parent, "offline-replay-hex", inspect, data);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(hex), FALSE);
    matrix_click(matrix_find(replay, "1×", FALSE));
    matrix_click(matrix_find(replay, "5×", FALSE));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(pause), FALSE);
    g_assert_false(gtk_check_button_get_active(GTK_CHECK_BUTTON(pause)));
    g_autofree char *complete = g_strdup_printf(_("Replay complete: %u/%u events"), count, count);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while ((!matrix_find(replay, complete, FALSE) || !matrix_replay_text(replay, "setpoint=")) &&
           g_get_monotonic_time() < deadline) matrix_spin(5);
    g_assert_nonnull(matrix_find(replay, complete, FALSE));
    g_assert_true(matrix_replay_text(replay, "setpoint="));
    gtk_check_button_set_active(GTK_CHECK_BUTTON(pause), TRUE);
    g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(pause)));
    matrix_dialog(replay, parent, "offline-replay", inspect, data);
    matrix_close_popup(replay);
}

static void matrix_telemetry(GtkWidget *analyzer, GtkWindow *parent,
                             TioCapture **capture_slot, TioLogModel *live_model,
                             int master, const char *directory, gpointer workspace,
                             MatrixReceive receive, MatrixInspect inspect, gpointer data)
{
    GtkWidget *plotter = matrix_plotter_open(analyzer);
    matrix_mapped(plotter);
    TioPlotterView *view = matrix_plotter_view(plotter);
    /* Repeated widths reuse the actual session history. Clear via its action. */
    matrix_click(matrix_find(plotter, "Clear", FALSE));
    g_assert_null(*capture_slot);
    g_autofree char *path = g_build_filename(directory, "adaptive-telemetry.tio-cap", NULL);
    g_autoptr(GError) error = NULL;
    *capture_slot = tio_capture_new(path, 1024 * 1024, 0, 2, 2 * 1024 * 1024,
                                   "115200 8N1; adaptive PTY thermal telemetry", &error);
    g_assert_no_error(error); g_assert_nonnull(*capture_slot);
    g_autofree char *waveform = matrix_waveform(workspace, receive);
    matrix_capture_finish(*capture_slot);
    g_assert_cmpstr(tio_capture_path(*capture_slot), ==, path);
    g_clear_pointer(capture_slot, tio_capture_unref);
    TioPlotterStats stats = tio_plotter_model_stats(view->model);
    g_assert_cmpuint(stats.channels, ==, 3); g_assert_cmpuint(stats.count, ==, 128);
    g_assert_cmpuint(stats.accepted, ==, 128); g_assert_cmpuint(stats.rejected, ==, 0);
    const char *names[] = {"setpoint", "probe", "case"};
    for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c) {
        gtk_check_button_set_active(view->channel[c], c < G_N_ELEMENTS(names));
        if (c < G_N_ELEMENTS(names)) {
            g_assert_cmpstr(tio_plotter_model_name(view->model, c), ==, names[c]);
            matrix_mapped(GTK_WIDGET(view->channel[c]));
        }
    }
    double low, high;
    g_assert_true(tio_plotter_model_range(view->model, 7, 128, &low, &high));
    g_assert_cmpfloat(low, >, 20); g_assert_cmpfloat(high, <, 30);
    matrix_wait_plotter_refresh(view);
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(view->plot);
    g_autoptr(GtkEventController) motion = NULL;
    for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        g_autoptr(GtkEventController) controller = g_list_model_get_item(controllers, i);
        if (GTK_IS_EVENT_CONTROLLER_MOTION(controller)) {
            motion = g_steal_pointer(&controller);
            break;
        }
    }
    g_assert_nonnull(motion);
    g_signal_emit_by_name(motion, "motion", gtk_widget_get_width(view->plot) / 2.0,
                          gtk_widget_get_height(view->plot) / 2.0);
    g_assert_true(view->pointer);
    g_assert_nonnull(strstr(gtk_label_get_text(view->readout), "setpoint: "));
    /* Model an idle pointer regardless of the real mouse position in GTK. */
    g_signal_handlers_block_matched(motion, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, view);
    matrix_dialog(plotter, parent, "telemetry-plotter", inspect, data);
    matrix_wait_plotter_refresh(view);
    g_autofree char *displayed = g_strdup(gtk_label_get_text(view->readout));
    tio_plotter_readout(view);
    g_assert_cmpstr(displayed, ==, gtk_label_get_text(view->readout));
    g_signal_handlers_unblock_matched(motion, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, view);
    graphene_rect_t plot_bounds;
    g_assert_true(gtk_widget_compute_bounds(view->plot, plotter, &plot_bounds));
    g_assert_cmpfloat(plot_bounds.origin.x, >=, 0);
    g_assert_cmpfloat(plot_bounds.origin.y, >=, 0);
    g_assert_cmpfloat(plot_bounds.origin.x + plot_bounds.size.width, <=, gtk_widget_get_width(plotter));
    g_assert_cmpfloat(plot_bounds.origin.y + plot_bounds.size.height, <=, gtk_widget_get_height(plotter));
    g_assert_cmpfloat(plot_bounds.size.height, >=, 100);
    guint overflow_index = 0;
    matrix_plotter_overflow(plotter, "auto", &overflow_index, inspect, data);
    gtk_check_button_set_active(view->automatic, FALSE);
    gtk_spin_button_set_value(view->minimum, 20);
    gtk_spin_button_set_value(view->maximum, 30);
    gtk_check_button_set_active(view->freeze, TRUE);
    matrix_dialog(plotter, parent, "telemetry-plotter-manual-frozen", inspect, data);
    overflow_index = 0;
    matrix_plotter_overflow(plotter, "manual-frozen", &overflow_index, inspect, data);
    matrix_close_popup(plotter);

    /* Verify the writer actually saw the transport stream; this file is then
     * passed untouched to the production asynchronous offline loader. */
    g_autoptr(GString) recorded = g_string_new(NULL);
    MatrixRecording recording = {.rx = recorded};
    TioReplay *check = tio_replay_load(path, matrix_capture_rx, &recording, &error);
    g_assert_no_error(error); g_assert_nonnull(check);
    guint count = tio_replay_count(check); g_assert_cmpuint(count, >, 1);
    while (tio_replay_step(check)) {}
    g_assert_cmpmem(recorded->str, recorded->len, waveform, strlen(waveform));
    tio_replay_free(check);
    guint64 revision = tio_log_model_revision(live_model);
    guint entries = tio_log_model_entries(live_model)->length;
    g_autofree char *before = NULL, *after = NULL;
    g_assert_true(g_file_get_contents(path, &before, NULL, &error)); g_assert_no_error(error);
    /* An idle peer has no pending TX; replay must leave it that way. */
    char byte;
    g_assert_cmpint(read(master, &byte, 1), ==, -1);
    g_assert_true(errno == EAGAIN || errno == EWOULDBLOCK);
    matrix_offline_replay(parent, path, count, &recording, inspect, data);
    g_assert_cmpuint(tio_log_model_revision(live_model), ==, revision);
    g_assert_cmpuint(tio_log_model_entries(live_model)->length, ==, entries);
    g_assert_cmpint(read(master, &byte, 1), ==, -1);
    g_assert_true(errno == EAGAIN || errno == EWOULDBLOCK);
    g_assert_true(g_file_get_contents(path, &after, NULL, &error)); g_assert_no_error(error);
    g_assert_cmpstr(before, ==, after);
    g_assert_cmpint(g_unlink(path), ==, 0);
}
