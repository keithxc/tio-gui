/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_composer.h"
static TioComposerReady probe(gpointer data)
{
    Tab *tab = data;
    if (!tab->connected || !tab->serial || tab->closing || tab->stopping) return TIO_COMPOSER_DISCONNECTED;
    if (tab->bridge || tio_transfer_active(tab->transfer) || tab->quick_send_timer ||
        tio_sequence_runner_active(tab->sequence_runner)) return TIO_COMPOSER_BUSY;
    /* Keep old TX/status barriers without consuming or waiting for RX. */
    if (!tio_native_send_ready(tab->serial)) return TIO_COMPOSER_BUSY;
    return TIO_COMPOSER_READY;
}
static gboolean send(GBytes *bytes, guint64 token, gpointer data, GError **error)
{
    (void)token; Tab *tab = data;
    if (probe(tab) != TIO_COMPOSER_READY) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, "Serial data channel is not ready"); return FALSE;
    }
    gboolean ok = tio_native_send_exclusive(tab->serial, bytes, error);
    if (ok && tab->capture) {
        gsize length; const guint8 *value = g_bytes_get_data(bytes, &length);
        tio_capture_record(tab->capture, TIO_CAPTURE_INPUT, value, length, g_get_monotonic_time());
    }
    return ok;
}
static void history(const char *text, gpointer data)
{
    Tab *tab = data; tio_settings_push_history(&tab->app->settings, text);
    if (tab->log_model) tio_log_model_command(tab->log_model, text, g_get_real_time());
}
static GPtrArray *items(gpointer data) { Tab *tab = data; return tab->app->settings.history; }
static void status(const char *message, gpointer data)
{ tio_native_console_set_status(data, message); }
void tio_native_composer_setup(Tab *tab)
{
    if (!tab || !tab->page) return;
    TioComposerBackend backend = {.probe=probe, .send=send, .history=history,
        .history_items=items, .translate=native_translate, .user=tab, .initial_mode=0, .status=status,
        .timed_interval_ms=&tab->config.timed_interval_ms, .timed_count=&tab->config.timed_count};
    tio_composer_attach(tab->page, tab->workspace.root, tab->send, tab->ending, tab->send_button, &backend);
    tio_composer_bind_hex(tab->page, tab->hex_tx);
}
