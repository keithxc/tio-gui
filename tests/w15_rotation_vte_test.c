/* SPDX-License-Identifier: GPL-3.0-only */
#define _XOPEN_SOURCE 600
#define _DEFAULT_SOURCE
#include "desktop_internal.h"
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>
#define MIB (1024U * 1024U)
static void spin(guint ms)
{
    gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
    while (g_get_monotonic_time() < end) {
        while (g_get_monotonic_time() < end && g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
}
#define WAIT(condition) G_STMT_START { \
    gint64 until_ = g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND; \
    while (!(condition) && g_get_monotonic_time() < until_) spin(2); \
    g_assert_true(condition); \
} G_STMT_END
static void remove_fixture(const char *directory)
{
    GDir *entries = g_dir_open(directory, 0, NULL); g_assert_nonnull(entries);
    const char *name;
    while ((name = g_dir_read_name(entries))) {
        g_autofree gchar *path = g_build_filename(directory, name, NULL);
        if (!g_file_test(path, G_FILE_TEST_IS_SYMLINK) && g_file_test(path, G_FILE_TEST_IS_DIR)) remove_fixture(path);
        else g_assert_cmpint(g_remove(path), ==, 0);
    }
    g_dir_close(entries); g_assert_cmpint(g_rmdir(directory), ==, 0);
}
static gint by_name(gconstpointer a, gconstpointer b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static void verify(const char *directory, const char *stem, const guint8 *bytes, gsize length)
{
    GDir *entries = g_dir_open(directory, 0, NULL); g_assert_nonnull(entries);
    g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_free); const char *name;
    while ((name = g_dir_read_name(entries)))
        if (g_str_has_prefix(name, stem) && strstr(name, "-part") && g_str_has_suffix(name, ".log"))
            g_ptr_array_add(files, g_build_filename(directory, name, NULL));
    g_dir_close(entries); g_ptr_array_sort(files, by_name);
    g_assert_cmpuint(files->len, ==, (length + MIB - 1) / MIB);
    gsize offset = 0;
    for (guint i = 0; i < files->len; i++) {
        g_autofree gchar *content = NULL; gsize size;
        g_assert_true(g_file_get_contents(g_ptr_array_index(files, i), &content, &size, NULL));
        g_assert_cmpuint(size, ==, MIN((gsize)MIB, length - offset));
        g_assert_cmpmem(content, size, bytes + offset, size); offset += size;
    }
    g_assert_cmpuint(offset, ==, length);
    g_autofree gchar *selected_name = g_strconcat(stem, ".log", NULL);
    g_autofree gchar *selected = g_build_filename(directory, selected_name, NULL);
    g_autofree gchar *content = NULL; g_assert_true(g_file_get_contents(selected, &content, NULL, NULL));
    g_assert_cmpstr(content, ==, "selected file stays intact");
}
static void configure(TioTab *tab, const char *directory, const char *name)
{
    gtk_editable_set_text(GTK_EDITABLE(tab->log_directory_entry), directory);
    gtk_editable_set_text(GTK_EDITABLE(tab->log_file_entry), name);
    gtk_check_button_set_active(tab->log_check, TRUE);
    gtk_check_button_set_active(tab->timestamp_check, FALSE);
    gtk_check_button_set_active(tab->log_strip_check, FALSE);
    /* A non-append choice still creates new exclusive rotation parts. The
     * production argv must force append only for reopening the child pipe. */
    gtk_check_button_set_active(tab->log_append_check, FALSE);
    tab->config.log_rotate_mb = 1; tab->config.log_rotate_seconds = 0; tab->config.log_keep_files = 0;
    g_autofree gchar *selected = g_build_filename(directory, name, NULL);
    g_assert_true(g_file_set_contents(selected, "selected file stays intact", -1, NULL));
    connect_tio(tab);
    WAIT(tab->observed_connected && tab->raw && tab->child_pid > 0);
    g_assert_nonnull(tab->rotating_log); g_assert_true(tab->log_closing);
}
static void receive(TioTab *tab, int master, const guint8 *bytes, gsize length)
{
    const guint64 before = tab->rx_bytes;
    gsize sent = 0;
    gint64 started = g_get_monotonic_time(), last_progress = started;
    while (sent < length || tab->rx_bytes - before < length) {
        gsize previous_sent = sent;
        guint64 previous_rx = tab->rx_bytes;
        if (sent < length) {
            ssize_t n = write(master, bytes + sent, MIN((gsize)8192, length - sent));
            if (n > 0) sent += (gsize)n;
            else g_assert_true(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR));
        }

        /* Let the VTE, the child's log pipe and the raw socket run whenever
         * they are ready. Sleeping on every write starves pending GUI work. */
        gboolean dispatched = g_main_context_iteration(NULL, FALSE);
        gint64 now = g_get_monotonic_time();
        if (sent != previous_sent || tab->rx_bytes != previous_rx)
            last_progress = now;
        else if (now - last_progress >= 10 * G_TIME_SPAN_SECOND)
            g_error("No PTY progress: sent=%" G_GSIZE_FORMAT "/%" G_GSIZE_FORMAT
                    " rx=%" G_GUINT64_FORMAT, sent, length, tab->rx_bytes - before);
        else if (!dispatched)
            g_usleep(100);
        g_assert_cmpuint(tab->rx_bytes - before, <=, length);
    }
    g_print("Received %" G_GSIZE_FORMAT " PTY bytes in %.3f seconds\n",
            length, (g_get_monotonic_time() - started) / (double)G_TIME_SPAN_SECOND);
    g_assert_false(tio_log_failed(tab->rotating_log));
}
int main(void)
{
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
    g_autofree gchar *directory = g_dir_make_tmp("w15-vte-rotation-XXXXXX", NULL); g_assert_nonnull(directory);
    g_autofree gchar *config = g_build_filename(directory, "config", NULL);
    g_autofree gchar *logs = g_build_filename(directory, "logs", NULL);
    g_assert_cmpint(g_mkdir_with_parents(logs, 0700), ==, 0);
    g_setenv("XDG_CONFIG_HOME", config, TRUE); g_setenv("TIO_GUI_LANGUAGE", "en", TRUE);
    g_setenv("GSETTINGS_BACKEND", "memory", TRUE);
    if (!gtk_init_check()) { remove_fixture(directory); g_print("VTE rotation requires Xvfb/display.\n"); return 77; }
    g_autofree gchar *tio = g_find_program_in_path("tio"); g_assert_nonnull(tio);
    g_assert_true(apply_language("en"));
    g_autoptr(GtkApplication) application = gtk_application_new("io.github.keithxc.tio_gui.W15Rotation", G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(application), NULL, NULL)); activate(application, NULL); spin(50);
    GtkWidget *window = g_object_get_data(G_OBJECT(application), "tio-gui-window"); g_assert_nonnull(window);
    TioApp *app = g_object_get_data(G_OBJECT(window), "tio-gui"); g_assert_nonnull(app); TioTab *tab = app->active;
    int master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC); g_assert_cmpint(master, >=, 0);
    g_assert_cmpint(grantpt(master), ==, 0); g_assert_cmpint(unlockpt(master), ==, 0);
    GtkStringList *devices = GTK_STRING_LIST(gtk_drop_down_get_model(tab->device_dropdown));
    gtk_string_list_append(devices, ptsname(master)); gtk_drop_down_set_selected(tab->device_dropdown, g_list_model_get_n_items(G_LIST_MODEL(devices)) - 1);
    gtk_check_button_set_active(tab->reconnect_check, FALSE); gtk_check_button_set_active(tab->highlight_toggle, FALSE);
    gsize length = 2 * MIB + 19; g_autofree guint8 *payload = g_malloc(length);
    for (gsize i = 0; i < length; i++) payload[i] = i % 80 == 79 ? '\n' : (guint8)('a' + i % 26);
    configure(tab, logs, "disconnect.log"); receive(tab, master, payload, length); disconnect_tio(tab);
    WAIT(tab->child_pid <= 0 && !tab->spawn_pending && !tab->log_closing);
    g_assert_null(tab->rotating_log); verify(logs, "disconnect", payload, length);
    /* Normal application close must wait for the child's logging fd to reach
     * EOF and for the final asynchronous part to close before destroying app. */
    configure(tab, logs, "quit.log"); receive(tab, master, payload, MIB + 37);
    app->close_confirmed = TRUE; gtk_window_close(GTK_WINDOW(window));
    WAIT(g_object_get_data(G_OBJECT(application), "tio-gui-window") == NULL);
    verify(logs, "quit", payload, MIB + 37);
    g_assert_cmpint(close(master), ==, 0); spin(30); g_clear_object(&application); remove_fixture(directory);
    g_print("Real tio/VTE rotation: exact PTY receive bytes, exclusive siblings, disconnect and quit drain passed\n"); return 0;
}
