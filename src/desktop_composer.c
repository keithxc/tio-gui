/* SPDX-License-Identifier: GPL-3.0-only */
#include "desktop_composer.h"
static TioComposerReady probe(gpointer data)
{
    TioTab *tab = data;
    if (tab->child_pid <= 0 || !tab->raw ||
        (tab->connection_checked && !tab->observed_connected)) return TIO_COMPOSER_DISCONNECTED;
    if (tab->raw->send_failed) return TIO_COMPOSER_FAILED;
    if (tio_transfer_active(tab->transfer) || tab->line_command_timer || tab->quick_send_timer || tio_sequence_runner_active(tab->sequence_runner))
        return TIO_COMPOSER_BUSY;
    if (tab->raw->sending) return TIO_COMPOSER_BUSY;
    return TIO_COMPOSER_READY;
}
static gboolean send(GBytes *bytes, guint64 token, gpointer data, GError **error)
{
    TioTab *tab = data;
    if (probe(tab) != TIO_COMPOSER_READY) return FALSE;
    gsize length; const guint8 *value = g_bytes_get_data(bytes, &length);
    GByteArray payload = {(guint8 *)value, (guint)length};
    g_object_set_data_full(G_OBJECT(tab->content), "tio-composer-write-token", g_memdup2(&token, sizeof token), g_free);
    gboolean ok = send_payload(tab, &payload);
    if (!ok) {
        g_object_set_data(G_OBJECT(tab->content), "tio-composer-write-token", NULL);
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Send failed");
    }
    return ok;
}
void tio_desktop_composer_written(TioTab *tab, gboolean ok)
{
    if (!tab || !tab->content) return;
    guint64 *token = g_object_get_data(G_OBJECT(tab->content), "tio-composer-write-token");
    if (!token) return;
    guint64 value = *token;
    g_object_set_data(G_OBJECT(tab->content), "tio-composer-write-token", NULL);
    tio_composer_complete(tab->content, value, ok);
}
static void history(const char *text, gpointer data)
{
    TioTab *tab = data;
    tio_settings_push_history(&tab->app->settings, text); refresh_history_ui(tab);
    tab->history_cursor = 0; g_clear_pointer(&tab->history_draft, g_free);
}
static GPtrArray *items(gpointer data) { TioTab *tab = data; return tab->app->settings.history; }
static void status(const char *message, gpointer data) { set_status(data, message); }
void tio_desktop_composer_setup(TioTab *tab)
{
    if (!tab || !tab->content) return;
    TioComposerBackend backend = {.probe=probe, .send=send, .history=history, .history_items=items,
        .translate=ui_translate, .user=tab, .clear_on_send=TRUE, .initial_mode=2, .status=status,
        .timed_interval_ms=&tab->config.timed_interval_ms, .timed_count=&tab->config.timed_count};
    tio_composer_attach(tab->content, tab->workspace.root, tab->send_entry, tab->line_ending_dropdown, tab->send_button, &backend);
}
