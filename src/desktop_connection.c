/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_display.h"
#include "crt_display.h"
#include "desktop_instrument.h"
#include "desktop_internal.h"
#include "serial_composer.h"
#include <sys/un.h>
#include "log_io.h"

static char parity_letter(const char *parity)
{
    if (g_strcmp0(parity, "even") == 0) {
        return 'E';
    }
    if (g_strcmp0(parity, "odd") == 0) {
        return 'O';
    }
    if (g_strcmp0(parity, "mark") == 0) {
        return 'M';
    }
    if (g_strcmp0(parity, "space") == 0) {
        return 'S';
    }
    return 'N';
}

void observe_connection(TioTab *tab)
{
    g_autofree gchar *device = tio_connection_device(tab->child_pid,
        tab->config.auto_connect == 0 ? tab->config.device : NULL);
    gboolean connected = device != NULL;
    gboolean changed = connected != tab->observed_connected ||
                       (connected && g_strcmp0(device, tab->observed_device) != 0);
    if (changed) {
        desktop_instrument_lines_cancel(tab);
        ++tab->connection_generation;
        if (tab->observed_connected) {
            tio_composer_disconnected(tab->content);
            g_clear_pointer(&tab->sequence_runner, tio_sequence_runner_free);
            g_clear_handle_id(&tab->quick_send_timer, g_source_remove);
            g_clear_pointer(&tab->quick_pending, g_byte_array_unref);
        }
    }
    tab->connection_checked = TRUE;
    tab->observed_connected = connected;
    tio_ui_set_connected_visual(tab->connect_button, tab->status_led, connected);
    if (!connected && tab->child_pid > 0 && tab->status_led)
        gtk_widget_add_css_class(tab->status_led, "is-reconnecting");
    tio_composer_refresh(tab->content);
    update_quick_buttons(tab);
    if (!changed) return;
    g_free(tab->observed_device);
    tab->observed_device = g_strdup(device);
    g_autofree gchar *message = NULL;
    if (connected) {
        if (tab->ever_connected) ++tab->reconnect_count;
        tab->ever_connected = TRUE;
        tab->connected_at = g_get_monotonic_time();
        message = g_strdup_printf(_("Connected to %s"), device);
    } else {
        g_free(tab->disconnect_reason);
        tio_transfer_cancel(tab->transfer);
        tab->disconnect_reason = g_strdup(_("tio no longer has the serial device open"));
        message = g_strdup(_("Device disconnected; waiting for tio to reconnect"));
    }
    if (tab->capture) {
        const char *event = connected ? device : tab->disconnect_reason;
        tio_capture_record(tab->capture, connected ? TIO_CAPTURE_CONNECT : TIO_CAPTURE_DISCONNECT,
                           (const guint8 *)event, strlen(event), g_get_monotonic_time());
    }
    set_status(tab, message);
    if (tab->config.connection_sound) gdk_display_beep(gdk_display_get_default());
    if (tab->config.connection_notify) {
        GtkApplication *application = gtk_window_get_application(GTK_WINDOW(tab->app->window));
        if (application) {
            g_autoptr(GNotification) notification = g_notification_new(_("Serial connection"));
            g_notification_set_body(notification, message);
            g_autofree gchar *id = g_strdup_printf("serial-%p", (void *)tab);
            g_application_send_notification(G_APPLICATION(application), id, notification);
        }
    }
}

void update_session_label(TioTab *tab)
{
    const char *device = tab->observed_device ? tab->observed_device : selected_string(tab->device_dropdown);
    const char *baud = selected_baud(tab);
    const char *data_bits = selected_string(tab->data_bits_dropdown);
    const char *stop_bits = selected_string(tab->stop_bits_dropdown);
    const char *parity = selected_string(tab->parity_dropdown);
    const char *flow = selected_string(tab->flow_dropdown);

    GString *text = g_string_new(NULL);
    g_string_append(text, device != NULL ? device : _("no device"));
    g_string_append_printf(text,
                           " · %s %s%c%s · %s",
                           baud != NULL && baud[0] != '\0' ? baud : "?",
                           data_bits != NULL ? data_bits : "?",
                           parity_letter(parity),
                           stop_bits != NULL ? stop_bits : "?",
                           flow != NULL ? flow : "?");

    if (tab->observed_connected) {
        gint64 seconds = (g_get_monotonic_time() - tab->connected_at) / G_USEC_PER_SEC;
        g_string_append_printf(text,
                               " · %02d:%02d:%02d",
                               (int)(seconds / 3600),
                               (int)((seconds / 60) % 60),
                               (int)(seconds % 60));
    }

    if (tab->child_pid > 0 && !tab->observed_connected)
        g_string_append_printf(text, " · %s", _("waiting for device"));
    if (tab->reconnect_count)
        g_string_append_printf(text, _(" · reconnects: %u"), tab->reconnect_count);
    if (tab->disconnect_reason)
        tio_ui_set_tooltip_if_changed(GTK_WIDGET(tab->status_label), tab->disconnect_reason);

    if (tab->child_pid > 0 && tab->raw != NULL) {
        g_autofree gchar *received = g_format_size(tab->rx_bytes);
        g_autofree gchar *rate = g_format_size(tab->rx_rate);
        g_string_append_printf(text, " · %s %s · %" G_GUINT64_FORMAT " %s · %s/s",
                               _("rx"), received, tab->rx_lines, _("lines"), rate);
    }

    if (tab->rotating_log) g_string_append_printf(text, " · %s", _("log rotating"));
    else if (tab->log_path != NULL) {
        GStatBuf info;
        if (g_stat(tab->log_path, &info) == 0) {
            g_autofree gchar *size = g_format_size((guint64)info.st_size);
            g_string_append_printf(text, " · %s %s", _("log"), size);
        } else {
            g_string_append_printf(text, " · %s", _("log pending"));
        }
    } else if (gtk_check_button_get_active(tab->log_check)) {
        g_string_append_printf(text, " · %s", _("log ready"));
    }

    tio_ui_set_label_if_changed(tab->session_label, text->str);
    update_tab_label(tab);
    g_autofree gchar *tooltip = tab->log_path != NULL
        ? g_strdup_printf("%s\n%s", text->str, tab->log_path)
        : g_strdup(text->str);
    tio_ui_set_tooltip_if_changed(GTK_WIDGET(tab->session_label), tooltip);
    g_string_free(text, TRUE);
}

static void rotating_log_closed(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; g_autoptr(TabRequest) request = data;
    g_autoptr(GtkWindow) window = g_weak_ref_get(&request->window);
    TioTab *tab = NULL; TioApp *app = window ? g_object_get_data(G_OBJECT(window), "tio-gui") : NULL;
    if (app) for (guint i = 0; i < app->tabs->len; i++) { TioTab *candidate = g_ptr_array_index(app->tabs, i); if (candidate->id == request->id) tab = candidate; }
    g_autoptr(GError) error = NULL; gboolean ok = tio_log_finish(result, &error);
    if (!tab) return;
    tab->log_closing = FALSE; g_clear_pointer(&tab->rotating_log, tio_log_unref);
    if (ok) return;
    tab->log_error = TRUE; set_status(tab, _("Could not finish writing the log"));
    if (tab->close_requested) {
        for (guint i = 0; i < app->tabs->len; i++) ((TioTab *)g_ptr_array_index(app->tabs, i))->close_requested = FALSE;
        tab->app->close_confirmed = FALSE; tab->app->close_settings_saved = FALSE;
        g_clear_handle_id(&tab->app->close_capture_timer, g_source_remove);
        g_clear_handle_id(&tab->deferred_close_timer, g_source_remove);
        gtk_widget_set_sensitive(tab->app->window, TRUE); gtk_widget_set_sensitive(tab->content, TRUE);
        GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", _("Could not finish writing the log"));
        gtk_alert_dialog_show(dialog, window); g_object_unref(dialog);
    }
}

static gboolean on_session_tick(gpointer user_data)
{
    TioTab *tab = user_data;

    if (tio_log_failed(tab->rotating_log)) { tab->log_error = TRUE; disconnect_tio(tab); set_status(tab, _("Could not finish writing the log")); }
    observe_connection(tab);
    desktop_display_tick(tab);
    desktop_instrument_refresh(tab);

    /* The tick is one second, so the byte delta is the rate. */
    tab->rx_rate = tab->rx_bytes - tab->rx_bytes_at_tick;
    tab->rx_bytes_at_tick = tab->rx_bytes;
    update_session_label(tab);

    if (!tab->rotating_log && tab->log_path != NULL && !tab->log_warning_shown && tab->app->settings.log_warning_mb > 0) {
        GStatBuf info;
        guint64 limit = (guint64)tab->app->settings.log_warning_mb * 1024U * 1024U;
        if (g_stat(tab->log_path, &info) == 0 && (guint64)info.st_size > limit) {
            tab->log_warning_shown = TRUE;
            g_autofree gchar *size = g_format_size((guint64)info.st_size);
            g_autofree gchar *message =
                g_strdup_printf(_("The session log has reached %s: %s"), size, tab->log_path);
            set_status(tab, message);
        }
    }
    return G_SOURCE_CONTINUE;
}

void stop_session_timer(TioTab *tab)
{
    if (tab->session_timer != 0) {
        g_source_remove(tab->session_timer);
        tab->session_timer = 0;
    }
}

void on_child_exited(VteTerminal *terminal, gint status, gpointer user_data)
{
    (void)terminal;
    TioTab *tab = user_data;

    g_object_set_data(G_OBJECT(tab->content), "log-reservation", NULL);
    tab->child_pid = -1;
    tab->observed_connected = FALSE;
    g_free(tab->disconnect_reason);
    tab->disconnect_reason = g_strdup_printf(_("tio exited with status %d"), status);
    stop_session_timer(tab);
    raw_tap_stop(tab);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->connect_button), TRUE);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->send_entry), FALSE);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->send_button), FALSE);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->hex_toggle), TRUE);
    update_quick_buttons(tab);
    gtk_button_set_label(tab->connect_button, _("Connect"));
    tio_ui_set_connected_visual(tab->connect_button, tab->status_led, FALSE);

    g_autofree gchar *message =
        tab->log_error ? g_strdup(_("Could not finish writing the log")) : g_strdup_printf(_("Disconnected (tio exit status: %d)"), status);
    set_status(tab, message);
    update_session_label(tab);
}

static void on_spawn_finished(VteTerminal *terminal, GPid pid, GError *error, gpointer user_data)
{
    (void)terminal;
    TioTab *tab = user_data;

    tab->spawn_pending = FALSE;
    g_clear_pointer(&tab->spawn_argv, g_strfreev);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->connect_button), TRUE);

    if (error != NULL) {
        g_autofree gchar *message =
            g_strdup_printf(_("Could not start tio: %s"), error->message);
        set_status(tab, message);
        g_object_set_data(G_OBJECT(tab->content), "log-reservation", NULL);
        tab->child_pid = -1;
        g_clear_pointer(&tab->log_path, g_free);
        raw_tap_stop(tab);
        gtk_button_set_label(tab->connect_button, _("Connect"));
        tio_ui_set_connected_visual(tab->connect_button, tab->status_led, FALSE);
        return;
    }

    tab->child_pid = pid;
    if (tab->close_requested) { (void)kill(pid, SIGHUP); return; }
    tab->connected_at = g_get_monotonic_time();
    raw_tap_start(tab);
    gtk_button_set_label(tab->connect_button, _("Disconnect"));
    tio_ui_set_connected_visual(tab->connect_button, tab->status_led, TRUE);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->send_entry), TRUE);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->send_button), TRUE);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->hex_toggle), FALSE);
    update_quick_buttons(tab);
    set_status(tab, _("Waiting for serial device…"));
    observe_connection(tab);
    stop_session_timer(tab);
    tab->session_timer = g_timeout_add_seconds(1, on_session_tick, tab);
    update_session_label(tab);
    focus_log_view(tab);
}

/* tio can name log files by itself, but then tio-gui would not know which file
   to watch or open, so the full path is always decided here. */
gchar *build_log_path(const TioSessionConfig *config)
{
    if (config->log_file != NULL && config->log_file[0] != '\0') {
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        g_autofree gchar *date = g_date_time_format(now, "%Y%m%d");
        g_autofree gchar *time = g_date_time_format(now, "%H%M%S");
        g_autofree gchar *device = config->device != NULL
                                       ? g_path_get_basename(config->device)
                                       : g_strdup("serial");
        g_autofree gchar *expanded = g_strdup(config->log_file);
        const struct {
            const char *token;
            const char *value;
        } replacements[] = {
            {"{device}", device}, {"{date}", date}, {"{time}", time},
        };
        for (gsize index = 0; index < G_N_ELEMENTS(replacements); ++index) {
            gchar **parts = g_strsplit(expanded, replacements[index].token, -1);
            g_free(expanded);
            expanded = g_strjoinv(replacements[index].value, parts);
            g_strfreev(parts);
        }
        if (g_path_is_absolute(expanded)) {
            return g_steal_pointer(&expanded);
        }
        return g_build_filename(config->log_directory, expanded, NULL);
    }

    g_autofree gchar *device = config->device != NULL
                                   ? g_path_get_basename(config->device)
                                   : g_strdup("serial");
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autofree gchar *stamp = g_date_time_format(now, "%Y%m%d-%H%M%S");
    g_autofree gchar *name = g_strdup_printf("tio-gui-%s-%s.log", device, stamp);
    return g_build_filename(config->log_directory, name, NULL);
}

/* ------------------------------------------------------------- raw tap */

/* tio's --socket multiplexes the serial stream to every connected client, and
   that copy is the bytes as received: --output-mode and --timestamp change
   only what the terminal renders. Reading it here gives the raw stream without
   scraping the rendered screen and without a proxy process of our own.

   Three streams stay independent: VTE renders the pty, tio writes the log, and
   this tap feeds anything that needs the bytes themselves. */

static gchar *build_socket_path(void)
{
    static guint serial = 0;
    g_autofree gchar *directory =
        g_build_filename(g_get_user_runtime_dir(), "tio-gui", NULL);
    if (g_mkdir_with_parents(directory, 0700) == -1) {
        return NULL;
    }
    g_autofree gchar *name = g_strdup_printf("s-%d-%u.sock", (int)getpid(), ++serial);
    gchar *path = g_build_filename(directory, name, NULL);
    if (strlen(path) >= sizeof(((struct sockaddr_un *)NULL)->sun_path)) {
        g_free(path);
        return NULL;
    }
    return path;
}

static gchar **build_tio_argv(const TioSessionConfig *config,
                              const char *log_path,
                              const char *socket_path)
{
    GPtrArray *arguments = g_ptr_array_new_with_free_func(g_free);

    g_ptr_array_add(arguments, g_strdup("tio"));
    g_ptr_array_add(arguments, g_strdup("--baudrate"));
    g_ptr_array_add(arguments, g_strdup(config->baud));
    g_ptr_array_add(arguments, g_strdup("--databits"));
    g_ptr_array_add(arguments, g_strdup(config->data_bits));
    g_ptr_array_add(arguments, g_strdup("--flow"));
    g_ptr_array_add(arguments, g_strdup(config->flow));
    g_ptr_array_add(arguments, g_strdup("--stopbits"));
    g_ptr_array_add(arguments, g_strdup(config->stop_bits));
    g_ptr_array_add(arguments, g_strdup("--parity"));
    g_ptr_array_add(arguments, g_strdup(config->parity));

    if (config->local_echo) {
        g_ptr_array_add(arguments, g_strdup("--local-echo"));
    }
    if (config->hex_output) {
        g_ptr_array_add(arguments, g_strdup("--output-mode"));
        g_ptr_array_add(arguments, g_strdup("hex16"));
    }
    if (config->output_delay > 0) {
        g_ptr_array_add(arguments, g_strdup("--output-delay"));
        g_ptr_array_add(arguments, g_strdup_printf("%u", config->output_delay));
    }
    if (config->output_line_delay > 0) {
        g_ptr_array_add(arguments, g_strdup("--output-line-delay"));
        g_ptr_array_add(arguments, g_strdup_printf("%u", config->output_line_delay));
    }

    if (config->timestamps) {
        g_ptr_array_add(arguments, g_strdup("--timestamp"));
        g_ptr_array_add(arguments, g_strdup("--timestamp-format"));
        g_ptr_array_add(arguments, g_strdup(config->timestamp_format));
    }
    if (config->logging && log_path != NULL) {
        g_ptr_array_add(arguments, g_strdup("--log"));
        g_ptr_array_add(arguments, g_strdup("--log-file"));
        g_ptr_array_add(arguments, g_strdup(log_path));
        if (config->log_append || config->log_rotate_mb || config->log_rotate_seconds) {
            g_ptr_array_add(arguments, g_strdup("--log-append"));
        }
        if (config->log_strip) {
            g_ptr_array_add(arguments, g_strdup("--log-strip"));
        }
    }

    if (socket_path != NULL) {
        g_ptr_array_add(arguments, g_strdup("--socket"));
        g_ptr_array_add(arguments, g_strdup_printf("unix:%s", socket_path));
    }

    tio_serial_options_append(arguments, config);
    if (config->auto_connect == 0) g_ptr_array_add(arguments, g_strdup(config->device));
    g_ptr_array_add(arguments, NULL);
    return (gchar **)g_ptr_array_free(arguments, FALSE);
}

void disconnect_tio(TioTab *tab)
{
    tio_composer_disconnected(tab->content);
    if (tab->child_pid <= 0) {
        return;
    }

    desktop_instrument_lines_cancel(tab);
    if (kill(tab->child_pid, SIGHUP) == -1 && errno != ESRCH) {
        g_autofree gchar *message =
            g_strdup_printf(_("Could not stop tio: %s"), g_strerror(errno));
        set_status(tab, message);
        return;
    }

    raw_tap_stop(tab);
    set_status(tab, _("Disconnecting…"));
}

void connect_tio(TioTab *tab)
{
    if (tab->log_closing) { set_status(tab, _("Finishing log…")); return; }
    tab->log_error = FALSE; const char *device = selected_string(tab->device_dropdown);
    const char *baud = selected_baud(tab);

    if ((device == NULL && gtk_drop_down_get_selected(tab->auto_connect_dropdown) == 0) || baud == NULL) {
        set_status(tab, _("Select a serial device and baud rate first"));
        return;
    }
    if (!baud_is_valid(baud)) {
        set_status(tab, _("Enter a valid baud rate from 1 to 4294967295"));
        gtk_widget_grab_focus(GTK_WIDGET(tab->custom_baud_entry));
        return;
    }

    g_autofree gchar *tio_path = g_find_program_in_path("tio");
    if (tio_path == NULL) {
        set_status(tab, _("tio was not found in PATH"));
        return;
    }

    if (tab_holding_device(tab->app, device, tab) != NULL) {
        g_autofree gchar *message =
            g_strdup_printf(_("Another session is already connected to %s"), device);
        set_status(tab, message);
        return;
    }

    capture_session_config(tab, &tab->config);
    g_autoptr(GError) options_error = NULL;
    if (!tio_serial_options_validate(&tab->config, &options_error)) {
        set_status(tab, options_error->message);
        return;
    }
    /* The last connection seeds whatever session is opened next. */
    tio_session_config_copy(&tab->app->settings.defaults, &tab->config);
    const TioSessionConfig *config = &tab->config;

    g_clear_pointer(&tab->log_path, g_free);
    tab->log_warning_shown = FALSE;
    int log_fd = -1;
    const int log_child_fd = 3; /* Dedicated inherited fd, separate from the PTY. */
    g_autofree gchar *spawn_log_path = NULL;
    if (config->logging) {
        if (config->log_directory[0] == '\0') {
            set_status(tab, _("Choose a log directory first"));
            return;
        }
        tab->log_path = build_log_path(config);
        g_autofree gchar *log_parent = g_path_get_dirname(tab->log_path);
        if (g_mkdir_with_parents(log_parent, 0750) == -1) {
            g_autofree gchar *message =
                g_strdup_printf(_("Could not create log directory: %s"), g_strerror(errno));
            set_status(tab, message);
            g_clear_pointer(&tab->log_path, g_free);
            return;
        }
        g_autoptr(GError) log_error = NULL;
        TioLogWriter *reservation = tio_log_open_rotating(tab->log_path,
            &(TioLogRotationPolicy){(guint64)config->log_rotate_mb * 1024 * 1024,
                config->log_rotate_seconds, config->log_keep_files}, &log_error);
        if (!reservation) {
            set_status(tab, log_error->message); g_clear_pointer(&tab->log_path, g_free); return;
        }
        gboolean rotating = config->log_rotate_mb || config->log_rotate_seconds;
        TabRequest *completion = rotating ? tab_request_new(tab, NULL) : NULL;
        log_fd = rotating ? tio_log_dup_fd_async(reservation, rotating_log_closed, completion, &log_error)
                          : tio_log_dup_fd(reservation, &log_error);
        if (log_fd < 0) {
            if (completion) tab_request_free(completion); tio_log_unref(reservation); set_status(tab, log_error->message);
            g_clear_pointer(&tab->log_path, g_free); return;
        }
#ifdef __linux__
        spawn_log_path = g_strdup_printf("/proc/self/fd/%d", log_child_fd);
#else
        spawn_log_path = g_strdup_printf("/dev/fd/%d", log_child_fd);
#endif
        if (rotating) { tab->rotating_log = reservation; tab->log_closing = TRUE; }
        else g_object_set_data_full(G_OBJECT(tab->content), "log-reservation", reservation, (GDestroyNotify)tio_log_unref);
    }

    raw_tap_stop(tab);
    tab->socket_path = build_socket_path();
    tab->rx_bytes = 0;
    tab->rx_lines = 0;
    tab->rx_bytes_at_tick = 0;
    tab->rx_rate = 0;
    tab->observed_connected = FALSE;
    tab->ever_connected = FALSE;
    tab->connection_checked = TRUE;
    tab->reconnect_count = 0;
    g_clear_pointer(&tab->observed_device, g_free);
    g_clear_pointer(&tab->disconnect_reason, g_free);

    g_free(tab->running_metadata);
    tab->running_metadata = g_strdup_printf("device=%s baud=%s data=%s stop=%s parity=%s flow=%s RS485=%u",
        config->device ? config->device : "auto", config->baud, config->data_bits, config->stop_bits,
        config->parity, config->flow, config->rs485);
    vte_terminal_reset(tab->terminal, TRUE, TRUE);
    /* Keep the selected filename for UI/metadata, but tio must reopen only the
     * pinned child fd, never the pathname used before identity reservation. */
    tab->spawn_argv = build_tio_argv(config, spawn_log_path, tab->socket_path);
    set_status(tab, _("Connecting…"));
    gtk_widget_set_sensitive(GTK_WIDGET(tab->connect_button), FALSE);

    tab->spawn_pending = TRUE;
    /* VTE owns log_fd from this call onward, including failure/cancellation. */
    vte_terminal_spawn_with_fds_async(tab->terminal,
                             VTE_PTY_DEFAULT,
                             NULL,
                             (const char *const *)tab->spawn_argv,
                             NULL,
                             log_fd >= 0 ? &log_fd : NULL,
                             log_fd >= 0 ? 1 : 0,
                             log_fd >= 0 ? &log_child_fd : NULL,
                             log_fd >= 0 ? 1 : 0,
                             G_SPAWN_SEARCH_PATH,
                             NULL,
                             NULL,
                             NULL,
                             -1,
                             NULL,
                             on_spawn_finished,
                             tab);
}

void on_connect_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioTab *tab = user_data;

    if (tab->child_pid > 0) {
        disconnect_tio(tab);
    } else {
        connect_tio(tab);
    }
}

void on_refresh_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    refresh_devices(user_data);
}

void on_clear_terminal_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioTab *tab = user_data;

    vte_terminal_reset(tab->terminal, TRUE, TRUE);
    stop_highlight_scroll(tab);
    tio_highlighter_clear(tab->highlighter);
    tio_crt_display_clear(tio_crt_display_get(tab->content));
}

void on_highlight_toggled(GtkCheckButton *button, gpointer user_data)
{
    TioTab *tab = user_data;
    gboolean active = gtk_check_button_get_active(button);
    gtk_stack_set_visible_child_name(tab->terminal_stack,
                                     active ? "highlight" : "terminal");
    update_scroll_button(tab);
    if (tab->search_bar && gtk_search_bar_get_search_mode(tab->search_bar)) search_run(tab, TRUE, TRUE);
    focus_log_view(tab);
}

void on_show_all_ttys_toggled(GtkCheckButton *button, gpointer user_data)
{
    (void)button;
    refresh_devices(user_data);
}

void on_serial_setting_changed(GtkDropDown *dropdown, GParamSpec *pspec, gpointer user_data)
{
    (void)dropdown;
    (void)pspec;
    update_session_label(user_data);
}

/* ------------------------------------------------------------------- send */
