/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_display.h"
#include "desktop_internal.h"
#include "desktop_instrument.h"
#include "serial_composer.h"
#include "command_deck.h"
#include "log_rotation_controls.h"

static gboolean close_after_capture(gpointer data)
{
    TioApp *app = data;
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *tab = g_ptr_array_index(app->tabs, i);
        if (tab->child_pid > 0 || tab->spawn_pending || tab->log_closing || !tio_capture_finished(tab->capture)) return G_SOURCE_CONTINUE;
    }
    app->close_capture_timer = 0;
    gtk_widget_set_sensitive(app->window, TRUE);
    gtk_window_close(GTK_WINDOW(app->window));
    return G_SOURCE_REMOVE;
}

gboolean app_has_live_sessions(TioApp *app)
{
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *tab = g_ptr_array_index(app->tabs, i);
        if (tab->child_pid > 0 || tab->spawn_pending || tab->log_closing || !tio_capture_finished(tab->capture)) return TRUE;
    }
    return FALSE;
}

static gboolean save_workspace(TioApp *app, GError **error)
{
    if (app->active != NULL) {
        capture_all_settings(app->active);
    }

    /* Always save the workspace. The restore preference controls startup, not
       whether disabling it discards the last session configurations. */
    tio_settings_clear_tabs(&app->settings);
    for (guint index = 0; index < app->tabs->len; ++index) {
        TioTab *tab = g_ptr_array_index(app->tabs, index);
        TioSessionConfig snapshot;
        tio_session_config_init(&snapshot);
        capture_session_config(tab, &snapshot);
        tio_settings_add_tab(&app->settings, &snapshot);
        tio_session_config_clear(&snapshot);
    }
    return tio_settings_save(&app->settings, error);
}

static gboolean close_window_after_dialog(gpointer data)
{
    GtkWindow *window = data;
    if (gtk_widget_get_visible(GTK_WIDGET(window))) gtk_window_close(window);
    return G_SOURCE_REMOVE;
}

static void on_confirm_window_close(GObject *source, GAsyncResult *result, gpointer data)
{
    GtkWindow *window = data;
    g_autoptr(GError) error = NULL;
    int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, &error);
    TioApp *app = g_object_get_data(G_OBJECT(window), "tio-gui");
    if (app && gtk_widget_get_visible(GTK_WIDGET(window))) {
        app->close_dialog_pending = FALSE;
        if (choice == 1) {
            app->close_confirmed = TRUE;
            /* GTK 4.14 still tears down the transient dialog after returning
               the result. Keep its parent alive until that teardown finishes. */
            g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, close_window_after_dialog,
                            g_object_ref(window), g_object_unref);
        }
    }
    g_object_unref(window);
}

static void destroy_transient_windows(GtkWindow *parent)
{
    /* GTK 4.14 can dispose a transient after its parent's final reference is
       gone. Disconnect its parent handlers while the parent is still valid.
       Snapshot first: destroying windows mutates the live toplevel model. */
    GListModel *windows = gtk_window_get_toplevels();
    g_autoptr(GPtrArray) children = g_ptr_array_new_with_free_func(g_object_unref);
    for (guint i = 0; i < g_list_model_get_n_items(windows); ++i) {
        GtkWindow *child = g_list_model_get_item(windows, i);
        if (gtk_window_get_transient_for(child) == parent)
            g_ptr_array_add(children, child);
        else
            g_object_unref(child);
    }
    for (guint i = 0; i < children->len; ++i) {
        GtkWindow *child = g_ptr_array_index(children, i);
        gtk_window_set_transient_for(child, NULL);
        gtk_window_destroy(child);
    }
}

gboolean on_window_close_request(GtkWindow *window, gpointer user_data)
{
    TioApp *app = user_data;

    if (!app->close_confirmed && app_has_live_sessions(app)) {
        if (!app->close_dialog_pending) {
            app->close_dialog_pending = TRUE;
            GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", _("Close all active sessions?"));
            gtk_alert_dialog_set_detail(dialog, _("Connections will stop and pending recordings will finish writing."));
            const char *buttons[] = {_("Cancel"), _("Close"), NULL};
            gtk_alert_dialog_set_buttons(dialog, buttons);
            gtk_alert_dialog_set_cancel_button(dialog, 0);
            gtk_alert_dialog_set_default_button(dialog, 0);
            gtk_alert_dialog_choose(dialog, window, NULL, on_confirm_window_close, g_object_ref(window));
            g_object_unref(dialog);
        }
        return TRUE;
    }
    /* Persist before stopping sessions. A lock conflict, damaged store or I/O
       error must leave the live workspace usable so it can be retried or
       exported. A deferred close re-enters this handler after capture drains;
       do not create a second settings generation on that path. */
    if (!app->close_settings_saved) {
        g_autoptr(GError) error = NULL;
        if (!save_workspace(app, &error)) {
            g_warning("Could not save settings: %s", error->message);
            GtkAlertDialog *dialog =
                gtk_alert_dialog_new(_("Could not save settings: %s"), error->message);
            gtk_alert_dialog_show(dialog, window);
            g_object_unref(dialog);
            app->close_confirmed = FALSE;
            return TRUE;
        }
        app->close_settings_saved = TRUE;
    }
    /* Stop every session, not just the visible one. */
    for (guint index = 0; index < app->tabs->len; ++index) {
        TioTab *tab = g_ptr_array_index(app->tabs, index);
        desktop_instrument_lines_cancel(tab);
        tab->close_requested = TRUE;
        if (tab->child_pid > 0) {
            (void)kill(tab->child_pid, SIGHUP);
        }
        stop_session_timer(tab);
        raw_tap_stop(tab);
        if (!tab->spawn_pending) g_clear_pointer(&tab->spawn_argv, g_strfreev);
    }

    gboolean draining = FALSE;
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *tab = g_ptr_array_index(app->tabs, i);
        draining |= tab->child_pid > 0 || tab->spawn_pending || tab->log_closing || !tio_capture_finished(tab->capture);
    }
    if (draining) {
        gtk_widget_set_sensitive(app->window, FALSE);
        if (!app->close_capture_timer) app->close_capture_timer = g_timeout_add(50, close_after_capture, app);
        return TRUE;
    }

    destroy_transient_windows(window);
    return FALSE;
}

void on_window_destroy(GtkWidget *window, gpointer user_data)
{
    (void)window;
    g_object_set_data(G_OBJECT(user_data), "tio-gui-window", NULL);
}

void tio_tab_free(TioTab *tab)
{
    if (tab == NULL) {
        return;
    }
    desktop_instrument_lines_cancel(tab);
    tab->close_requested = TRUE;
    tio_command_deck_page_shutdown(tab->content);
    tio_composer_shutdown(tab->content);
    desktop_display_cleanup(tab);
    g_object_set_data(G_OBJECT(tab->content), "instrument-tab", NULL);
    g_clear_handle_id(&tab->highlight_cursor_timer, g_source_remove);
    tab->search_disposed = TRUE;
    g_clear_handle_id(&tab->search_refresh, g_source_remove);
    g_clear_pointer(&tab->search_query_key, g_free);

    if (tab->quick_window) {
        GtkWidget *quick = tab->quick_window;
        g_object_remove_weak_pointer(G_OBJECT(quick), (gpointer *)&tab->quick_window);
        tab->quick_window = NULL;
        gtk_window_destroy(GTK_WINDOW(quick));
    }
    if (tab->sequence_window) gtk_window_destroy(GTK_WINDOW(tab->sequence_window));
    if (tab->analyzer_window) gtk_window_destroy(GTK_WINDOW(tab->analyzer_window));
    g_clear_pointer(&tab->log_model, tio_log_model_free);
    g_clear_pointer(&tab->rotating_log, tio_log_unref);
    stop_session_timer(tab);
    raw_tap_stop(tab);
    if (tab->deferred_close_timer) g_source_remove(tab->deferred_close_timer);
    if (tab->transfer_timer) g_source_remove(tab->transfer_timer);
    g_clear_pointer(&tab->transfer, tio_transfer_free);
    if (tab->capture_timer) g_source_remove(tab->capture_timer);
    g_clear_pointer(&tab->capture, tio_capture_unref);
    g_clear_pointer(&tab->running_metadata, g_free);
    g_clear_pointer(&tab->highlighter, tio_highlighter_free);
    g_clear_pointer(&tab->spawn_argv, g_strfreev);
    g_clear_pointer(&tab->log_path, g_free);
    g_clear_pointer(&tab->history_draft, g_free);
    g_clear_pointer(&tab->search_pattern, g_free);
    g_clear_pointer(&tab->pending_profile_delete, g_free);
    g_clear_pointer(&tab->observed_device, g_free);
    g_clear_pointer(&tab->disconnect_reason, g_free);
    tio_log_rotation_controls_shutdown(g_object_get_data(G_OBJECT(tab->content), "log-rotation-controls"));
    tio_session_config_clear(&tab->config);
    g_clear_object(&tab->content);
    g_free(tab);
}

/* Owned by the window, so it runs after every session has been torn down. */
void tio_app_free(gpointer data)
{
    TioApp *app = data;

    if (app->close_capture_timer) g_source_remove(app->close_capture_timer);
    if (app->settings_preview_timer != 0) {
        g_source_remove(app->settings_preview_timer);
        app->settings_preview_timer = 0;
    }
    if (app->tabs != NULL) {
        for (guint index = 0; index < app->tabs->len; ++index) {
            tio_tab_free(g_ptr_array_index(app->tabs, index));
        }
        g_clear_pointer(&app->tabs, g_ptr_array_unref);
    }
    app->active = NULL;
    tio_settings_clear(&app->settings);
    g_free(app);
}

/* --------------------------------------------------------------------- UI */
