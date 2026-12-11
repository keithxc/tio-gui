/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"
#include "command_deck.h"
#include "ui_language.h"
#include "serial_composer.h"
static gboolean available(TioTab *tab)
{
    return tab->child_pid > 0 && tab->raw && !tab->raw->sending && !tab->raw->send_failed &&
        (!tab->connection_checked || tab->observed_connected) &&
        !tio_composer_active(tab->content) && !tab->line_command_timer &&
        !tio_sequence_runner_active(tab->sequence_runner) && !tio_transfer_active(tab->transfer);
}
static gboolean due(gpointer data)
{
    TioTab *tab = data; tab->quick_send_timer = 0;
    if (available(tab) && tab->quick_pending) send_payload(tab, tab->quick_pending);
    else set_status(tab, _("Stop the current send before starting another"));
    g_clear_pointer(&tab->quick_pending, g_byte_array_unref); return G_SOURCE_REMOVE;
}
static gboolean send_command(const TioQuickCommand *c, gpointer data, GError **error)
{
    TioTab *tab = data;
    if (!available(tab) || tab->quick_send_timer) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Stop the current send before starting another")); return FALSE;
    }
    g_autoptr(GByteArray) bytes = c->mode == 2
        ? tio_payload_build_literal(c->payload, c->ending, c->crc, error)
        : tio_payload_build(c->payload, c->mode == 1, c->ending, c->crc, error);
    if (!bytes) return FALSE;
    if (!c->delay) return send_payload(tab, bytes);
    tab->quick_pending = g_byte_array_ref(bytes);
    tab->quick_send_timer = g_timeout_add(c->delay, due, tab);
    set_status(tab, _("Send scheduled; disconnect to cancel")); return TRUE;
}
static void session_free(gpointer data)
{
    TioSessionConfig *c = data; tio_session_config_clear(c); g_free(c);
}
static gboolean save(gpointer data, GError **error)
{
    TioTab *tab = data;
    TioSettings candidate = tab->app->settings;
    candidate.tab_configs = g_ptr_array_new_with_free_func(session_free);
    for (guint i = 0; i < tab->app->tabs->len; ++i) {
        TioTab *other = tab->app->tabs->pdata[i];
        TioSessionConfig snapshot; tio_session_config_init(&snapshot);
        capture_session_config(other, &snapshot);
        tio_settings_add_tab(&candidate, &snapshot); tio_session_config_clear(&snapshot);
    }
    gboolean ok = tio_settings_save(&candidate, error);
    if (ok) {
        g_ptr_array_unref(tab->app->settings.tab_configs);
        tab->app->settings.tab_configs = candidate.tab_configs;
    } else g_ptr_array_unref(candidate.tab_configs);
    return ok;
}
void desktop_deck_attach(TioTab *tab)
{
    if (g_object_get_data(G_OBJECT(tab->content), "tio-command-deck")) return;
    TioCommandDeckCallbacks cb = {send_command, tio_composer_load, save, ui_translate};
    GtkWidget *deck = tio_command_deck_new(tab->content, &tab->config, &cb, tab);
    tio_command_deck_mount(deck, tab->workspace.quick, tab->workspace.side);
    if (tab->customize_quick_buttons) gtk_widget_set_visible(GTK_WIDGET(tab->customize_quick_buttons), FALSE);
    for (guint i = 0; i < TIO_GUI_QUICK_BUTTON_COUNT; ++i)
        if (tab->quick_buttons[i]) gtk_widget_set_visible(GTK_WIDGET(tab->quick_buttons[i]), FALSE);
}
