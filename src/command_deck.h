/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include "settings.h"
#include "quick_groups.h"

typedef struct {
    /* send must reject active sequence/auto/delayed/transfer operations both
     * when scheduling and at delivery; it owns transport cancellation. */
    gboolean (*send)(const TioQuickCommand *, gpointer, GError **);
    void (*load)(GtkWidget *page, const char *payload, guint mode, guint ending, guint crc);
    gboolean (*save)(gpointer, GError **);
    const char *(*translate)(const char *);
} TioCommandDeckCallbacks;
/* page/config/data must outlive deck. The deck owns its cancellable file work;
 * destroy/unparent it before freeing session state. No global palette changes. */
GtkWidget *tio_command_deck_new(GtkWidget *page, TioSessionConfig *config,
                               const TioCommandDeckCallbacks *callbacks, gpointer data);
void tio_command_deck_refresh(GtkWidget *deck);
/* Call before backend/config destruction, including externally retained pages. */
void tio_command_deck_shutdown(GtkWidget *deck);
/* bottom: horizontal wrap GtkBox; side: plain vertical GtkBox beside console.
 * Initially bottom, behind the workspace Commands toggle. Closing Commands
 * hides the right dock too; dock controls remain reachable after reopening.
 * Macros wrap inside a vertically scrollable viewport at the bottom and form
 * one vertical column at the right. Unbounded user names remain scrollable. */
void tio_command_deck_mount(GtkWidget *deck, GtkWidget *bottom, GtkWidget *side);
void tio_command_deck_page_shutdown(GtkWidget *page);
void tio_command_deck_page_refresh(GtkWidget *page);
