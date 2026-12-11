/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_console_private.h"
#include "serial_tools.h"
#include "serial_composer.h"

static GtkWidget *sequence_analyzer_source(Tab *tab) { return tab->page; }
static gboolean sequence_composer_active(Tab *tab) { return tio_composer_active(tab->page); }
static gboolean sequence_connected(Tab *tab) { return tab->connected && !tab->bridge; }
static gboolean sequence_save(Tab *tab, GError **error) { return tio_native_console_save(tab->app, error); }
static TioSequenceSendResult sequence_send(TioSequenceOperation operation, const GByteArray *payload, gpointer data)
{
    Tab *tab = data;
    if (!tab->connected || tab->bridge) return TIO_SEQUENCE_ERROR;
    if (!tio_native_send_ready(tab->serial)) return TIO_SEQUENCE_WAIT;
    if (operation == TIO_SEQUENCE_PROBE) return TIO_SEQUENCE_ACCEPT;
    if (operation != TIO_SEQUENCE_WRITE || !payload) return TIO_SEQUENCE_ERROR;
    if (!payload->len) return TIO_SEQUENCE_ACCEPT;
    g_autoptr(GBytes) bytes = g_bytes_new(payload->data, payload->len);
    return tio_native_send_exclusive(tab->serial, bytes, NULL) ? TIO_SEQUENCE_ACCEPT : TIO_SEQUENCE_ERROR;
}
#include "sequence_ui.h"

/* The shared editor and transport adapters remain private to this TU. */
TioSequenceSendResult tio_native_console_sequence_send(TioSequenceOperation operation, const GByteArray *payload, gpointer data)
{
    return sequence_send(operation, payload, data);
}
void tio_native_console_on_sequences_clicked(GtkButton *button, gpointer data)
{
    on_sequences_clicked(button, data);
}
void tio_native_console_on_analyzer_clicked(GtkButton *button, gpointer data)
{
    on_analyzer_clicked(button, data);
}
