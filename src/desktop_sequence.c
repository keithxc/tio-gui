/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"
#include "serial_composer.h"

TioSequenceSendResult sequence_send(TioSequenceOperation op, const GByteArray *bytes, gpointer data)
{
    TioTab *tab = data;
    if (tab->child_pid <= 0 || !tab->raw || tab->raw->send_failed ||
        (tab->connection_checked && !tab->observed_connected)) return TIO_SEQUENCE_ERROR;
    if (tab->raw->sending) return TIO_SEQUENCE_WAIT;
    if (op == TIO_SEQUENCE_PROBE) return TIO_SEQUENCE_ACCEPT;
    if (op != TIO_SEQUENCE_WRITE || !bytes) return TIO_SEQUENCE_ERROR;
    if (!bytes->len) return TIO_SEQUENCE_ACCEPT;
    return send_payload(tab, bytes) ? TIO_SEQUENCE_ACCEPT : TIO_SEQUENCE_ERROR;
}

static GtkWidget *sequence_analyzer_source(TioTab *tab) { return tab->content; }
static gboolean sequence_composer_active(TioTab *tab) { return tio_composer_active(tab->content); }
static gboolean sequence_connected(TioTab *tab) { return tab->raw && tab->child_pid > 0; }
static gboolean sequence_save(TioTab *tab, GError **error) { return tio_settings_save(&tab->app->settings, error); }

#define TIO_SEQUENCE_UI_API
#include "sequence_ui.h"
