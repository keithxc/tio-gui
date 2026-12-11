/* SPDX-License-Identifier: GPL-3.0-only */
#include "../src/analyzer.c"
#include <glib/gstdio.h>
#include "analyzer_binary_vectors.h"
static void exercise(void)
{
    TioLogModel *model = tio_log_model_new();
    const char *logs = "INFO temp=20 voltage=3.3\nERROR temp=25 voltage=3.2\n{\"temp\":22,\"voltage\":3.1,\"nested\":{\"name\":\"board\"}}\n";
    tio_log_model_feed(model, (const guint8 *)logs, strlen(logs), 1000000);
    GtkWidget *parent = gtk_window_new();
    GtkWidget *window = tio_analyzer_new(GTK_WINDOW(parent), model);
    Analyzer *view = g_object_get_data(G_OBJECT(window), "analyzer");
    gtk_editable_set_text(GTK_EDITABLE(view->fields_entry), "temp,voltage");
    apply_filter(NULL, view);
    tick(view);
    g_assert_cmpuint(view->ids->len, ==, 3);
    g_assert_cmpuint(view->points[0]->len, ==, 3);
    g_assert_cmpuint(view->points[1]->len, ==, 3);
    gtk_check_button_set_active(view->follow, FALSE);
    tio_log_model_feed(model, (const guint8 *)"DEBUG temp=23\n", 14, 2000000);
    tick(view);
    g_assert_cmpuint(view->ids->len, ==, 3);
    gtk_check_button_set_active(view->follow, TRUE);
    tick(view);
    g_assert_cmpuint(view->ids->len, ==, 4);
    gtk_editable_set_text(GTK_EDITABLE(view->filter_entry), "ERROR");
    apply_filter(NULL, view); tick(view);
    g_assert_cmpuint(view->ids->len, ==, 1);
    g_assert_cmpuint(view->points[0]->len, ==, 1);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view->list);
    GtkTextIter start; gtk_text_buffer_get_start_iter(buffer, &start);
    gtk_text_buffer_place_cursor(buffer, &start);
    select_entry(NULL, 1, 0, 0, view);
    g_assert_nonnull(gtk_widget_get_first_child(GTK_WIDGET(view->details)));
    gtk_editable_set_text(GTK_EDITABLE(view->extract_entry), "temp=(?<temp>[0-9]+)");
    apply_filter(NULL, view); tick(view);
    g_assert_cmpuint(view->points[0]->len, ==, 1);
    g_assert_cmpfloat(g_array_index(view->points[0], Point, 0).y, ==, 25);
    g_autofree gchar *preset = rules_export(view);
    gtk_editable_set_text(GTK_EDITABLE(view->fields_entry), "wrong");
    g_assert_true(rules_import(view, preset, strlen(preset), NULL));
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(view->fields_entry)), ==, "temp,voltage");
    g_assert_false(rules_import(view, "[parser]\nversion=99\n", 20, NULL));
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(view->filter_entry)), ==, "ERROR");
    gtk_editable_set_text(GTK_EDITABLE(view->filter_entry), "");
    gtk_editable_set_text(GTK_EDITABLE(view->extract_entry), "");
    apply_filter(NULL, view); tick(view);
    if (g_getenv("TIO_TEST_SCREENSHOT")) {
        gint64 until = g_get_monotonic_time() + 300000;
        while (g_get_monotonic_time() < until) { g_main_context_iteration(NULL, FALSE); g_usleep(1000); }
        g_autoptr(GdkPaintable) paintable = gtk_widget_paintable_new(window);
        GtkSnapshot *snapshot = gtk_snapshot_new();
        gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), gtk_widget_get_width(window), gtk_widget_get_height(window));
        g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
        g_autoptr(GdkTexture) texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, NULL);
        g_assert_true(gdk_texture_save_to_png(texture, g_getenv("TIO_TEST_SCREENSHOT")));
    }
    gtk_window_destroy(GTK_WINDOW(window)); gtk_window_destroy(GTK_WINDOW(parent));
    tio_log_model_free(model);
}
static void playback(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-playback-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "test.tiocap", NULL);
    TioCapture *capture = tio_capture_new(path, 4096, 0, 2, 8192, "115200", NULL);
    const char *line = "INFO temp=42\n";
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_RX, (const guint8 *)line, strlen(line), 1000000));
    const guint8 bytes[] = {0, 0x14, 0xff};
    g_assert_true(tio_capture_record(capture, TIO_CAPTURE_TX, bytes, sizeof bytes, 1100000));
    tio_capture_stop(capture);
    while (!tio_capture_finished(capture)) g_main_context_iteration(NULL, TRUE);
    tio_capture_unref(capture);
    GtkWidget *parent = gtk_window_new();
    TioLogModel *model = tio_log_model_new();
    GtkWidget *window = tio_analyzer_new(GTK_WINDOW(parent), model);
    Analyzer *view = g_object_get_data(G_OBJECT(window), "analyzer");
    ReplayLoad *load = g_new0(ReplayLoad, 1);
    load->path = g_strdup(path); load->view = view;
    g_weak_ref_init(&load->window, window);
    GTask *task = g_task_new(NULL, NULL, replay_loaded, NULL);
    g_task_set_task_data(task, load, replay_load_free);
    g_task_run_in_thread(task, replay_load_worker); g_object_unref(task);
    gint64 until = g_get_monotonic_time() + 3000000;
    while (!view->replay && g_get_monotonic_time() < until) { g_main_context_iteration(NULL, FALSE); g_usleep(1000); }
    g_assert_nonnull(view->replay);
    g_assert_cmpuint(tio_log_model_entries(model)->length, ==, 0);
    gtk_spin_button_set_value(view->replay_speed, 10);
    gtk_check_button_set_active(view->replay_pause, FALSE);
    while (!tio_replay_finished(view->replay) && g_get_monotonic_time() < until) { g_main_context_iteration(NULL, FALSE); g_usleep(1000); }
    g_assert_true(tio_replay_finished(view->replay));
    g_assert_cmpuint(tio_log_model_entries(model)->length, ==, 2);
    TioLogEntry *last = g_queue_peek_tail((GQueue *)tio_log_model_entries(model));
    g_assert_nonnull(strstr(last->text, "TX 00 14 FF"));
    gtk_window_destroy(GTK_WINDOW(window)); gtk_window_destroy(GTK_WINDOW(parent));
    tio_log_model_free(model);
    g_remove(path); g_rmdir(directory);
}
static void preset_validation(void)
{
    const char *valid = "[parser]\nversion=1\ntrigger=INFO\nextract=\nfields=temp\nlevels=127\npoints=500\nregex=false\ncase-sensitive=false\n";
    g_assert_true(rules_import(NULL, valid, strlen(valid), NULL));
    const char *keys[] = {"levels", "regex", "case-sensitive"};
    for (guint i = 0; i < G_N_ELEMENTS(keys); ++i) {
        g_autoptr(GKeyFile) file = g_key_file_new();
        g_assert_true(g_key_file_load_from_data(file, valid, strlen(valid), G_KEY_FILE_NONE, NULL));
        g_key_file_set_string(file, "parser", keys[i], "invalid");
        g_autofree gchar *invalid = g_key_file_to_data(file, NULL, NULL);
        g_autoptr(GError) error = NULL;
        g_assert_false(rules_import(NULL, invalid, strlen(invalid), &error));
        g_assert_nonnull(error);
        g_key_file_remove_key(file, "parser", keys[i], NULL);
        g_autofree gchar *missing = g_key_file_to_data(file, NULL, NULL);
        g_assert_false(rules_import(NULL, missing, strlen(missing), NULL));
    }
}

static void summaries_and_plot(void)
{
    TioLogModel *model = tio_log_model_new();
    tio_log_model_command(model, "first\ncontinuation\rrecord", 1);
    tio_log_model_command(model, "second", 2);
    GtkWidget *parent = gtk_window_new();
    GtkWidget *window = tio_analyzer_new(GTK_WINDOW(parent), model);
    Analyzer *view = g_object_get_data(G_OBJECT(window), "analyzer");
    apply_filter(NULL, view); tick(view);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view->list);
    g_assert_cmpint(gtk_text_buffer_get_line_count(buffer), ==, 3);
    GtkTextIter line;
    gtk_text_buffer_get_iter_at_line(buffer, &line, 1);
    gtk_text_buffer_place_cursor(buffer, &line);
    select_entry(NULL, 1, 0, 0, view);
    GtkWidget *raw = gtk_widget_get_first_child(GTK_WIDGET(view->details));
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(raw)), ==, "second");
    /* A normal constant series at large magnitude must stay drawable. */
    Point point = {1, 1e30}; g_array_append_val(view->points[0], point);
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 400, 200);
    cairo_t *cr = cairo_create(surface);
    draw_plot(view->plot, cr, 400, 200, view);
    g_assert_cmpint(cairo_status(cr), ==, CAIRO_STATUS_SUCCESS);
    cairo_destroy(cr); cairo_surface_destroy(surface);
    /* Depth exhaustion must stop traversal even when a container has children. */
    g_autoptr(JsonNode) root = json_node_new(JSON_NODE_ARRAY);
    JsonArray *array = json_array_new();
    for (guint i = 0; i < 20; ++i) json_array_add_int_element(array, i);
    json_node_take_array(root, array);
    guint budget = 5;
    append_json(view->details, "test", root, 16, &budget);
    g_assert_cmpuint(budget, ==, 4);
    view->replay_status_locked = TRUE;
    gtk_label_set_text(view->replay_status, "Loading recording…");
    tick(view);
    g_assert_cmpstr(gtk_label_get_text(view->replay_status), ==, "Loading recording…");
    gtk_window_destroy(GTK_WINDOW(window)); gtk_window_destroy(GTK_WINDOW(parent));
    tio_log_model_free(model);
}

/* Opt-in evidence only: no matrix or unrelated windows are required. */
static void binary_screenshot(Analyzer *view, const char *state)
{
    const char *prefix = g_getenv("TIO_TEST_BINARY_SCREENSHOT");
    if (!prefix) return;
    GtkSettings *settings = gtk_settings_get_default();
    gboolean old_dark = FALSE;
    g_object_get(settings, "gtk-application-prefer-dark-theme", &old_dark, NULL);
    gboolean expanded = gtk_expander_get_expanded(view->binary_expander);
    gtk_expander_set_expanded(view->binary_expander, TRUE);
    for (guint dark = 0; dark < 2; ++dark) {
        g_object_set(settings, "gtk-application-prefer-dark-theme", dark != 0, NULL);
        gint64 until = g_get_monotonic_time() + 300000;
        while (g_get_monotonic_time() < until) { g_main_context_iteration(NULL, FALSE); g_usleep(1000); }
        g_autoptr(GdkPaintable) paintable = gtk_widget_paintable_new(view->window);
        GtkSnapshot *snapshot = gtk_snapshot_new();
        gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), gtk_widget_get_width(view->window), gtk_widget_get_height(view->window));
        g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
        g_autoptr(GdkTexture) texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(view->window)), node, NULL);
        g_autofree gchar *path = g_strdup_printf("%s-%s-%s.png", prefix, state, dark ? "dark" : "light");
        g_assert_true(gdk_texture_save_to_png(texture, path));
    }
    g_object_set(settings, "gtk-application-prefer-dark-theme", old_dark, NULL);
    gtk_expander_set_expanded(view->binary_expander, expanded);
}

static void binary_history(void)
{
    TioLogModel *model = tio_log_model_new();
    GtkWidget *parent = gtk_window_new(), *owner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    g_object_ref_sink(owner);
    const guint8 frame[] = {1,3,0,0,0,10,0xc5,0xcd};
    tio_analyzer_record_frame(owner, TRUE, frame, sizeof frame, 100);
    GtkWidget *window = tio_analyzer_new(GTK_WINDOW(parent), model);
    Analyzer *view = g_object_get_data(G_OBJECT(window), "analyzer");
    tio_analyzer_set_frame_source(window, owner);
    g_assert_nonnull(strstr(gtk_label_get_text(view->binary_result), "CRC valid"));
    g_assert_nonnull(strstr(gtk_label_get_text(view->binary_result), "slave 1"));
    g_assert_cmpuint(view->binary_selected, ==, 1);
    g_assert_true(gtk_widget_get_visible(GTK_WIDGET(view->binary_badge)));
    g_assert_cmpstr(gtk_label_get_text(view->binary_badge), ==, "CRC OK");
    g_assert_true(gtk_widget_has_css_class(GTK_WIDGET(view->binary_badge), "crc-ok"));
    g_assert_true(gtk_label_get_selectable(view->binary_result));
    g_assert_null(strstr(gtk_label_get_text(view->binary_result), "poly 0x1021"));
    binary_screenshot(view, "ok");
    guint8 bad[8]; memcpy(bad, frame, 8); bad[7] ^= 1;
    tio_analyzer_record_frame(owner, FALSE, bad, sizeof bad, 200);
    GListModel *closed_model = gtk_drop_down_get_model(view->binary_choice);
    g_object_ref(closed_model);
    tick(view); /* Closed inspector does not rebuild its dropdown. */
    g_assert_true(gtk_drop_down_get_model(view->binary_choice) == closed_model);
    g_assert_cmpuint(view->binary_selected, ==, 1);
    gtk_expander_set_expanded(view->binary_expander, TRUE);
    g_assert_cmpuint(view->binary_selected, ==, 2); /* Initial mode follows latest. */
    g_object_unref(closed_model);
    g_assert_true(gtk_widget_get_visible(GTK_WIDGET(view->binary_badge)));
    g_assert_cmpstr(gtk_label_get_text(view->binary_badge), ==, "CRC BAD");
    g_assert_true(gtk_widget_has_css_class(GTK_WIDGET(view->binary_badge), "crc-bad"));
    binary_screenshot(view, "bad");
    binary_latest(NULL, view);
    g_assert_nonnull(strstr(gtk_label_get_text(view->binary_result), "bad CRC"));
    g_assert_nonnull(strstr(gtk_label_get_text(view->binary_result), "TX"));
    gtk_drop_down_set_selected(view->binary_choice, 0);
    tio_analyzer_record_frame(owner, FALSE, bad, sizeof bad, 250);
    tick(view);
    g_assert_cmpuint(view->binary_selected, ==, 1); /* Explicit choice stays pinned. */
    g_assert_cmpstr(gtk_label_get_text(view->binary_badge), ==, "CRC OK");
    for (guint i = 0; i < 130; ++i) tio_analyzer_record_frame(owner, TRUE, frame, 8, i);
    tick(view);
    g_assert_cmpuint(view->frames->len, ==, 128);
    g_assert_nonnull(strstr(gtk_label_get_text(view->binary_result), "expired"));
    tio_analyzer_record_frame(owner, TRUE, frame, 8, 500); tick(view);
    g_assert_nonnull(strstr(gtk_label_get_text(view->binary_result), "expired"));
    g_assert_false(gtk_widget_get_visible(GTK_WIDGET(view->binary_badge)));
    binary_latest(NULL, view);
    guint64 previous = view->binary_selected;
    tio_analyzer_record_frame(owner, FALSE, bad, sizeof bad, 550); tick(view);
    g_assert_cmpuint(view->binary_selected, >, previous); /* Latest action stays live. */
    g_assert_cmpstr(gtk_label_get_text(view->binary_badge), ==, "CRC BAD");
    const guint8 noise[] = {0xff, 0xff, 0xff, 0xff, 0xff};
    tio_analyzer_record_frame(owner, TRUE, noise, sizeof noise, 560); tick(view);
    g_assert_false(gtk_widget_get_visible(GTK_WIDGET(view->binary_badge)));
    g_assert_nonnull(strstr(gtk_label_get_text(view->binary_result), "Unclassified binary / noise; no supported Modbus shape"));
    g_assert_null(strstr(gtk_label_get_text(view->binary_result), "slave"));
    g_assert_null(strstr(gtk_label_get_text(view->binary_result), "function"));
    tio_analyzer_record_frame(owner, TRUE, frame, 3, 570); tick(view);
    g_assert_false(gtk_widget_get_visible(GTK_WIDGET(view->binary_badge)));
    guint8 large[4097] = {0};
    tio_analyzer_record_frame(owner, TRUE, large, sizeof large, 600);
    binary_latest(NULL, view);
    g_assert_nonnull(strstr(gtk_label_get_text(view->binary_result), "not evaluated"));
    g_assert_false(gtk_widget_get_visible(GTK_WIDGET(view->binary_badge)));
    AnalyzerFrame *last = g_ptr_array_index(view->frames, view->frames->len - 1);
    g_assert_cmpuint(g_bytes_get_size(last->bytes), ==, 4096);
    clear_analysis(NULL, view);
    g_assert_cmpuint(view->frames->len, ==, 0);
    g_assert_nonnull(strstr(gtk_label_get_text(view->binary_result), "No retained"));
    g_assert_false(gtk_widget_get_visible(GTK_WIDGET(view->binary_badge)));
    /* Replay RX and TX use original bytes, independent of HEX display setting. */
    tio_analyzer_set_frame_source(window, window);
    replay_event(TIO_CAPTURE_RX, frame, 8, 700, view);
    replay_event(TIO_CAPTURE_TX, bad, 8, 800, view);
    replay_event(TIO_CAPTURE_INPUT, frame, 8, 900, view);
    tick(view); g_assert_cmpuint(view->frames->len, ==, 2);
    binary_latest(NULL, view);
    g_assert_nonnull(strstr(gtk_label_get_text(view->binary_result), "bad CRC"));
    gtk_window_destroy(GTK_WINDOW(window)); gtk_window_destroy(GTK_WINDOW(parent));
    g_object_unref(owner); tio_log_model_free(model);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
#ifdef TIO_NATIVE_I18N
    /* Assertions below use English source text, independent of host defaults. */
    g_assert_true(native_set_language("en"));
#endif
    gtk_init();
    g_test_add_func("/analyzer/binary-vectors", binary_vectors);
    g_test_add_func("/analyzer/binary-history", binary_history);
    g_test_add_func("/analyzer/preset-validation", preset_validation);
    g_test_add_func("/analyzer/summaries-plot-details", summaries_and_plot);
    g_test_add_func("/analyzer/filter-fields-plot-pause", exercise);
    g_test_add_func("/analyzer/async-offline-playback", playback);
    return g_test_run();
}
