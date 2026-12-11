/* SPDX-License-Identifier: GPL-3.0-only */
#include "win_wave.h"
#include "command_deck.h"
#include "serial_composer.h"
#include "windows_console_session.h"
#include "windows_console_runtime.h"
typedef struct { GWeakRef page; guint64 generation; GBytes *bytes; } Delayed;
static void delayed_free(gpointer data)
{ Delayed *d = data; g_weak_ref_clear(&d->page); g_bytes_unref(d->bytes); g_free(d); }
static gboolean deliver(gpointer data)
{
    Delayed *d = data; g_autoptr(GtkWidget) page = g_weak_ref_get(&d->page);
    Tab *tab = page ? g_object_get_data(G_OBJECT(page), "tab") : NULL;
    if (!tab) return G_SOURCE_REMOVE;
    tab->quick_send_timer = 0;
    if (tab->closing || tab->stopping || tab->connection_generation != d->generation || !tab->connected) return G_SOURCE_REMOVE;
    if (win_wave_busy(tab) || !tio_native_send_ready(tab->serial)) {
        set_status(tab, _("Stop the current send before starting another")); return G_SOURCE_REMOVE;
    }
    g_autoptr(GError) error = NULL;
    if (!tio_native_send_exclusive(tab->serial, d->bytes, &error)) set_status(tab, error->message);
    return G_SOURCE_REMOVE;
}
static gboolean send_command(const TioQuickCommand *command, gpointer data, GError **error)
{
    Tab *tab = data;
    if (!tab->connected || tab->closing || tab->stopping || win_wave_busy(tab) || !tio_native_send_ready(tab->serial)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Connect and stop the current send before starting another"));
        return FALSE;
    }
    g_autoptr(GByteArray) payload = command->mode == 2
        ? tio_payload_build_literal(command->payload, command->ending, command->crc, error)
        : tio_payload_build(command->payload, command->mode == 1, command->ending, command->crc, error);
    if (!payload || !payload->len) return FALSE;
    g_autoptr(GBytes) bytes = g_bytes_new(payload->data, payload->len);
    if (!command->delay) return tio_native_send_exclusive(tab->serial, bytes, error);
    Delayed *d = g_new0(Delayed, 1); g_weak_ref_init(&d->page, tab->page);
    d->generation = tab->connection_generation; d->bytes = g_bytes_ref(bytes);
    tab->quick_send_timer = g_timeout_add_full(G_PRIORITY_DEFAULT, command->delay, deliver, d, delayed_free);
    return TRUE;
}
static gboolean save(gpointer data, GError **error)
{ Tab *tab = data; return windows_console_save(tab->app, error); }
void win_wave_deck_attach(Tab *tab)
{
    TioCommandDeckCallbacks callbacks = {.send=send_command, .load=tio_composer_load,
        .save=save, .translate=windows_console_native_translate};
    GtkWidget *deck = tio_command_deck_new(tab->page, &tab->config, &callbacks, tab);
    tio_command_deck_mount(deck, tab->workspace.quick, tab->workspace.side);
}
