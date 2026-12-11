/* SPDX-License-Identifier: GPL-3.0-only */
static void check_sequence_real_tio(void)
{
    const char *path = g_getenv("TIO_TEST_SOCKET");
    if (!path) { g_test_skip("Set TIO_TEST_SOCKET using socket_acceptance.py"); return; }
    TioTab tab = {0};
    tab.child_pid = 1;
    tab.status_label = GTK_LABEL(g_object_ref_sink(gtk_label_new("")));
    TioRawTap *tap = g_new0(TioRawTap, 1);
    tap->reference_count = 1;
    tap->tab = &tab;
    tap->cancellable = g_cancellable_new();
    g_autoptr(GSocketAddress) address = g_unix_socket_address_new(path);
    g_autoptr(GSocketClient) client = g_socket_client_new();
    tap->connection = g_socket_client_connect(client, G_SOCKET_CONNECTABLE(address), NULL, NULL);
    g_assert_nonnull(tap->connection);
    tab.raw = tap;
    TioSequence *sequence = tio_sequence_new("Real tio acceptance");
    tio_sequence_add(sequence, "00 14 FF", 1, 0, 0, 100);
    tio_sequence_add(sequence, "01 03 00 00 00 0A", 1, 0, 2, 0);
    tab.sequence_runner = tio_sequence_runner_new(sequence, FALSE, sequence_send, &tab, NULL);
    gint64 until = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (tio_sequence_runner_active(tab.sequence_runner) && g_get_monotonic_time() < until) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_false(tio_sequence_runner_active(tab.sequence_runner));
    g_assert_false(tio_sequence_runner_failed(tab.sequence_runner));
    raw_tap_stop(&tab);
    tio_sequence_free(sequence);
    g_object_unref(tab.status_label);
}

/* The app/window registration and page ownership match a real desktop tab. */
#include "../src/desktop_composer.h"
#include "../src/desktop_instrument.h"
static void serial_fixture_init(TioApp *app, TioTab *tab)
{
    tio_settings_init(&app->settings);
    tio_session_config_init(&tab->config);
    tab->app = app; tab->id = 1;
    app->tabs = g_ptr_array_new(); g_ptr_array_add(app->tabs, tab); app->active = tab;
    app->window = g_object_ref_sink(gtk_window_new());
    g_object_set_data(G_OBJECT(app->window), "tio-gui", app);
    tab->content = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    g_object_set_data(G_OBJECT(tab->content), "instrument-tab", tab);
    tab->workspace = tio_workspace_ui_new();
    gtk_box_append(GTK_BOX(tab->content), tab->workspace.root);
    tab->status_label = GTK_LABEL(gtk_label_new(""));
    gtk_box_append(GTK_BOX(tab->content), GTK_WIDGET(tab->status_label));
    tab->terminal = VTE_TERMINAL(vte_terminal_new());
    gtk_box_append(GTK_BOX(tab->workspace.console), GTK_WIDGET(tab->terminal));
    gtk_window_set_child(GTK_WINDOW(app->window), tab->content);
    gtk_window_set_default_size(GTK_WINDOW(app->window), 800, 600);
    gtk_window_present(GTK_WINDOW(app->window));
    g_autoptr(TabRequest) request = tab_request_new(tab, NULL);
    g_assert_true(tab_request_resolve(request, GTK_WINDOW(app->window)) == tab);
}
static void serial_fixture_clear(TioApp *app, TioTab *tab)
{
    desktop_instrument_lines_cancel(tab);
    tio_composer_shutdown(tab->content);
    raw_tap_stop(tab);
    tab->close_requested = TRUE;
    g_object_set_data(G_OBJECT(tab->content), "instrument-tab", NULL);
    g_object_set_data(G_OBJECT(app->window), "tio-gui", NULL);
    g_ptr_array_set_size(app->tabs, 0); app->active = NULL;
    gtk_window_destroy(GTK_WINDOW(app->window));
    g_object_unref(app->window); g_object_unref(tab->content);
    g_ptr_array_unref(app->tabs);
    g_free(tab->observed_device); g_free(tab->disconnect_reason);
    tio_session_config_clear(&tab->config); tio_settings_clear(&app->settings);
}
static void check_line_controls_real_tio(void)
{
    const char *fd_text = g_getenv("TIO_TEST_CONTROL_FD");
    if (!fd_text) { g_test_skip("Run serial_line_acceptance.py for the isolated tio PTY"); return; }
    TioApp app = {0}; TioTab tab = {0}; serial_fixture_init(&app, &tab);
    /* The unchanged Python acceptance supplies only the control master, not a
     * child pid/device. Exercise explicit advanced fallback, never pretend it
     * is a verified hardware session. Its driver log and serial peer are the
     * authoritative success/no-leak checks. */
    tab.child_pid = 1; tab.connection_checked = tab.observed_connected = TRUE;
    g_autoptr(VtePty) pty = vte_pty_new_foreign_sync(dup(atoi(fd_text)), NULL, NULL);
    g_assert_nonnull(pty); vte_terminal_set_pty(tab.terminal, pty);
    g_autoptr(GPtrArray) scripts = g_ptr_array_new_with_free_func(g_free);
    const char *actions[] = {"dtr-high", "dtr-low", "rts-high", "rts-low", "dtr-pulse", "rts-pulse", "break"};
    for (guint i = 0; i < G_N_ELEMENTS(actions); ++i) {
        GtkWidget *button = g_object_ref_sink(gtk_button_new());
        g_object_set_data(G_OBJECT(button), "line-action", (gpointer)actions[i]);
        on_line_control(GTK_BUTTON(button), &tab);
        gint64 until = g_get_monotonic_time() + 6 * G_TIME_SPAN_SECOND;
        while ((g_object_get_data(G_OBJECT(tab.content), "line-preparing") || tab.line_command_timer) &&
               g_get_monotonic_time() < until) {
            g_main_context_iteration(NULL, FALSE); g_usleep(1000);
        }
        g_assert_null(g_object_get_data(G_OBJECT(tab.content), "line-preparing"));
        g_assert_cmpuint(tab.line_command_timer, ==, 0);
        g_assert_null(tab.line_command_path);
        g_assert_nonnull(strstr(gtk_label_get_text(tab.status_label), "submitted"));
        /* CLI submission does not establish any hardware state. */
        g_assert_cmpuint(GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(tab.content), "lines-supported")), ==, 0);
        if (i < 4) {
            g_assert_cmpuint(tab.line_script_paths->len, ==, i + 1);
            const char *script = g_ptr_array_index(tab.line_script_paths, i);
            g_assert_true(g_file_test(script, G_FILE_TEST_IS_REGULAR));
            g_ptr_array_add(scripts, g_strdup(script));
        }
        until = g_get_monotonic_time() + 200000;
        while (g_get_monotonic_time() < until) { g_main_context_iteration(NULL, FALSE); g_usleep(1000); }
        g_object_unref(button);
    }
    serial_fixture_clear(&app, &tab);
    g_assert_null(tab.line_script_paths);
    for (guint i = 0; i < scripts->len; ++i)
        g_assert_false(g_file_test(g_ptr_array_index(scripts, i), G_FILE_TEST_EXISTS));
}

static void check_reconnect_observer(void)
{
    const char *pid_text = g_getenv("TIO_TEST_TIO_PID");
    const char *device = g_getenv("TIO_TEST_TIO_DEVICE");
    if (!pid_text || !device) { g_test_skip("Run reconnect_acceptance.py"); return; }
    TioApp app = {0}; TioTab tab = {0}; serial_fixture_init(&app, &tab);
    g_free(tab.config.device); tab.config.device = g_strdup(device);
    tab.child_pid = atoi(pid_text);
    tab.send_entry = GTK_ENTRY(gtk_entry_new());
    tab.send_button = GTK_BUTTON(gtk_button_new());
    const char *endings[] = {"None", "LF", "CR", "CRLF", NULL};
    tab.line_ending_dropdown = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(endings));
    tio_adaptive_bar_append(tab.workspace.send, GTK_WIDGET(tab.send_entry), 90);
    tio_adaptive_bar_append(tab.workspace.send, GTK_WIDGET(tab.line_ending_dropdown), 40);
    tio_adaptive_bar_append(tab.workspace.send, GTK_WIDGET(tab.send_button), 100);
    tab.connect_button = GTK_BUTTON(gtk_button_new()); tab.status_led = gtk_label_new("");
    tio_adaptive_bar_append(tab.workspace.toolbar, GTK_WIDGET(tab.connect_button), 100);
    tio_adaptive_bar_append(tab.workspace.toolbar, tab.status_led, 90);
    /* A real raw backend satisfies the shared composer's READY probe. No
     * sending is needed to test observer -> composer sensitivity refresh. */
    int pair[2]; g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, pair), ==, 0);
    g_autoptr(GError) error = NULL;
    g_autoptr(GSocket) socket = g_socket_new_from_fd(pair[0], &error);
    g_assert_no_error(error);
    TioRawTap *tap = g_new0(TioRawTap, 1); tap->reference_count = 1; tap->tab = &tab;
    tap->cancellable = g_cancellable_new();
    tap->connection = g_socket_connection_factory_create_connection(socket); tab.raw = tap;
    tio_desktop_composer_setup(&tab);
    tio_composer_load(tab.content, "reconnect probe", 2, 0, 0);
    for (guint stage = 0; stage < 3; ++stage) {
        gint64 until = g_get_monotonic_time() + 8 * G_TIME_SPAN_SECOND;
        gboolean expected = stage != 1;
        do {
            observe_connection(&tab);
            if (tab.observed_connected == expected) break;
            g_usleep(10000);
        } while (g_get_monotonic_time() < until);
        g_assert_cmpint(tab.observed_connected, ==, expected);
        g_assert_cmpint(gtk_widget_get_sensitive(GTK_WIDGET(tab.send_button)), ==, expected);
        g_assert_cmpint(gtk_widget_has_css_class(GTK_WIDGET(tab.connect_button), "is-connected"), ==, expected);
        g_assert_cmpint(gtk_widget_has_css_class(tab.status_led, "is-live"), ==, expected);
        g_assert_cmpint(gtk_widget_has_css_class(tab.status_led, "is-reconnecting"), ==, !expected);
        g_print("WATCH_%u\n", stage);
        fflush(stdout);
    }
    g_assert_cmpuint(tab.reconnect_count, ==, 1);
    g_assert_nonnull(tab.disconnect_reason);
    serial_fixture_clear(&app, &tab);
    close(pair[1]);
}
