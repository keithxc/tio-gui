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

static void check_line_controls_real_tio(void)
{
    const char *fd_text = g_getenv("TIO_TEST_CONTROL_FD");
    if (!fd_text) { g_test_skip("Run serial_line_acceptance.py for the isolated tio PTY"); return; }
    TioTab tab = {0};
    tab.child_pid = 1;
    tab.status_label = GTK_LABEL(g_object_ref_sink(gtk_label_new("")));
    tab.terminal = VTE_TERMINAL(vte_terminal_new());
    g_autoptr(VtePty) pty = vte_pty_new_foreign_sync(dup(atoi(fd_text)), NULL, NULL);
    g_assert_nonnull(pty);
    vte_terminal_set_pty(tab.terminal, pty);
    GtkWidget *window = gtk_window_new();
    gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(tab.terminal));
    gtk_window_set_default_size(GTK_WINDOW(window), 800, 400);
    gtk_window_present(GTK_WINDOW(window));
    const char *actions[] = {"dtr-high", "dtr-low", "rts-high", "rts-low", "dtr-pulse", "rts-pulse", "break"};
    for (guint i = 0; i < G_N_ELEMENTS(actions); ++i) {
        GtkWidget *button = g_object_ref_sink(gtk_button_new());
        g_object_set_data(G_OBJECT(button), "line-action", (gpointer)actions[i]);
        on_line_control(GTK_BUTTON(button), &tab);
        gint64 until = g_get_monotonic_time() + 6 * G_TIME_SPAN_SECOND;
        while (tab.line_command_timer && g_get_monotonic_time() < until) {
            g_main_context_iteration(NULL, FALSE); g_usleep(1000);
        }
        g_assert_cmpuint(tab.line_command_timer, ==, 0);
        if (i < 4) g_assert_cmpstr(gtk_label_get_text(tab.status_label), ==,
                                  "Line command submitted; inspect tio response");
        until = g_get_monotonic_time() + 200000;
        while (g_get_monotonic_time() < until) {
            g_main_context_iteration(NULL, FALSE); g_usleep(1000);
        }
        g_object_unref(button);
    }
    raw_tap_stop(&tab);
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(tab.status_label);
}

static void check_reconnect_observer(void)
{
    const char *pid_text = g_getenv("TIO_TEST_TIO_PID");
    const char *device = g_getenv("TIO_TEST_TIO_DEVICE");
    if (!pid_text || !device) { g_test_skip("Run reconnect_acceptance.py"); return; }
    TioTab tab = {0};
    tio_session_config_init(&tab.config);
    tab.config.device = g_strdup(device);
    tab.child_pid = atoi(pid_text);
    tab.status_label = GTK_LABEL(g_object_ref_sink(gtk_label_new("")));
    tab.send_entry = GTK_ENTRY(g_object_ref_sink(gtk_entry_new()));
    tab.send_button = GTK_BUTTON(g_object_ref_sink(gtk_button_new()));
    tab.connect_button = GTK_BUTTON(g_object_ref_sink(gtk_button_new()));
    tab.status_led = g_object_ref_sink(gtk_label_new(""));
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
    g_free(tab.disconnect_reason);
    g_free(tab.observed_device);
    g_object_unref(tab.status_label);
    g_object_unref(tab.send_entry);
    g_object_unref(tab.send_button);
    g_object_unref(tab.connect_button);
    g_object_unref(tab.status_led);
    tio_session_config_clear(&tab.config);
}
