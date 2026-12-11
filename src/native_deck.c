/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_console_private.h"
#include "command_deck.h"
#include "serial_composer.h"
static gboolean available(Tab *tab)
{
    return !tab->closing && !tab->stopping && !tio_composer_active(tab->page) && tab->connected && !tab->bridge && tio_native_send_ready(tab->serial) &&
        !tio_sequence_runner_active(tab->sequence_runner) && !tio_transfer_active(tab->transfer);
}
static gboolean due(gpointer data)
{
    Tab *tab = data; tab->quick_send_timer = 0;
    g_autoptr(GError) error = NULL;
    if (!available(tab)) tio_native_console_set_status(tab, _("Stop the current send before starting another"));
    else if (tab->quick_pending && !tio_native_send_exclusive(tab->serial, tab->quick_pending, &error))
        tio_native_console_set_status(tab, error ? error->message : _("Operation failed"));
    g_clear_pointer(&tab->quick_pending, g_bytes_unref); return G_SOURCE_REMOVE;
}
static gboolean send_command(const TioQuickCommand *c, gpointer data, GError **error)
{
    Tab *tab = data;
    if (!available(tab) || tab->quick_send_timer) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Stop the current send before starting another")); return FALSE;
    }
    g_autoptr(GByteArray) bytes = c->mode == 2
        ? tio_payload_build_literal(c->payload, c->ending, c->crc, error)
        : tio_payload_build(c->payload, c->mode == 1, c->ending, c->crc, error);
    if (!bytes) return FALSE;
    g_autoptr(GBytes) wire = g_bytes_new(bytes->data, bytes->len);
    if (!c->delay) return tio_native_send_exclusive(tab->serial, wire, error);
    tab->quick_pending = g_bytes_ref(wire);
    tab->quick_send_timer = g_timeout_add(c->delay, due, tab);
    tio_native_console_set_status(tab, _("Send scheduled; disconnect to cancel")); return TRUE;
}
static void session_free(gpointer data)
{
    TioSessionConfig *c = data; tio_session_config_clear(c); g_free(c);
}
static gboolean save(gpointer data, GError **error)
{
    Tab *tab = data; App *app = tab->app;
    /* Keep the last saved copies intact until the store accepts the candidate. */
    TioSettings candidate = app->settings;
    candidate.tab_configs = g_ptr_array_new_with_free_func(session_free);
    candidate.native_tools_version = 1;
    if (app->restore_tabs) candidate.restore_tabs = tio_native_console_checked(app->restore_tabs);
    for (guint i = 0; i < app->tabs->len; ++i) {
        Tab *other = app->tabs->pdata[i]; tio_native_console_snapshot(other);
        tio_settings_add_tab(&candidate, &other->config);
    }
    gboolean ok = tio_native_console_ensure_settings_directory(app, error) &&
        tio_settings_save_to_store(&candidate, app->settings_path, error);
    if (ok) {
        g_ptr_array_unref(app->settings.tab_configs);
        app->settings.tab_configs = candidate.tab_configs;
        app->settings.native_tools_version = candidate.native_tools_version;
        app->settings.restore_tabs = candidate.restore_tabs;
    } else g_ptr_array_unref(candidate.tab_configs);
    return ok;
}
void native_deck_attach(Tab *tab)
{
    if (g_object_get_data(G_OBJECT(tab->page), "tio-command-deck")) return;
    TioCommandDeckCallbacks cb = {send_command, tio_composer_load, save, native_translate};
    GtkWidget *deck = tio_command_deck_new(tab->page, &tab->config, &cb, tab);
    tio_command_deck_mount(deck, tab->workspace.quick, tab->workspace.side);
    for (guint i = 0; i < TIO_GUI_QUICK_BUTTON_COUNT; ++i)
        if (tab->quick.buttons[i]) gtk_widget_set_visible(GTK_WIDGET(tab->quick.buttons[i]), FALSE);
    gtk_widget_set_visible(GTK_WIDGET(tab->quick.customize), FALSE);
}
