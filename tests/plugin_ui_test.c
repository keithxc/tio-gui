/* SPDX-License-Identifier: GPL-3.0-only */
#include "../src/plugin_ui.c"
static void validation(void)
{
    g_assert_true(plugin_text_valid("valid 中文", strlen("valid 中文")));
    g_assert_false(plugin_text_valid("a\0b", 3));
    g_assert_false(plugin_text_valid("\xff", 1));
    g_autofree gchar *limit = g_strnfill(65536, 'a');
    g_autofree gchar *large = g_strnfill(65537, 'a');
    g_assert_true(plugin_text_valid(limit, 65536)); g_assert_false(plugin_text_valid(large, 65537));
    g_autoptr(GFile) directory = g_file_new_for_path(".");
    g_autoptr(GError) error = NULL;
    g_autofree gchar *invalid = read_plugin(directory, NULL, &error);
    g_assert_null(invalid); g_assert_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
    g_clear_error(&error);
    g_autoptr(GFile) source = g_file_new_for_path(__FILE__);
    g_autofree gchar *loaded = read_plugin(source, NULL, &error);
    g_assert_no_error(error); g_assert_nonnull(loaded);
}
static void exercise(void)
{
    GtkWidget *parent = gtk_window_new();
    GtkWidget *window = tio_plugin_window(GTK_WINDOW(parent), "temp=42");
    Editor *editor = g_object_get_data(G_OBJECT(window), "plugin-editor");
    run(NULL, editor);
    gint64 deadline = g_get_monotonic_time() + 4000000;
    while (editor->cancel && g_get_monotonic_time() < deadline) { g_main_context_iteration(NULL, FALSE); g_usleep(1000); }
    g_assert_null(editor->cancel);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(editor->output);
    GtkTextIter begin, end; gtk_text_buffer_get_bounds(buffer, &begin, &end);
    g_autofree gchar *text = gtk_text_buffer_get_text(buffer, &begin, &end, FALSE);
    g_assert_nonnull(strstr(text, "temp=42"));
    run(NULL, editor);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(editor->source), "function transform(){return 'new source';}", -1);
    gtk_text_buffer_set_text(buffer, "New source loaded", -1);
    deadline = g_get_monotonic_time() + 4000000;
    while (editor->cancel && g_get_monotonic_time() < deadline) { g_main_context_iteration(NULL,FALSE); g_usleep(1000); }
    g_assert_null(editor->cancel);
    gtk_text_buffer_get_bounds(buffer,&begin,&end);
    g_autofree gchar *unchanged = gtk_text_buffer_get_text(buffer,&begin,&end,FALSE);
    g_assert_cmpstr(unchanged,==,"New source loaded");
    run(NULL,editor);
    gtk_window_destroy(GTK_WINDOW(window));
    deadline = g_get_monotonic_time() + 2500000;
    while (g_get_monotonic_time() < deadline) { g_main_context_iteration(NULL, FALSE); g_usleep(1000); }
    gtk_window_destroy(GTK_WINDOW(parent));
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL); gtk_init();
    g_test_add_func("/plugin-ui/file-validation", validation);
    g_test_add_func("/plugin-ui/result-close-cancel", exercise); return g_test_run();
}
