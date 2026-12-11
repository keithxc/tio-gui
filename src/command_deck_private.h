/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "command_deck.h"
typedef struct {
    GtkWidget *root, *page, *keys, *group, *name, *label, *payload;
    GtkWidget *mode, *ending, *crc, *delay, *color, *status;
    GtkWidget *editor, *add, *context, *manage, *scroll, *controls;
    GtkWidget *bottom, *side, *anchor;
    TioSessionConfig *config;
    TioCommandDeckCallbacks cb;
    gpointer data;
    guint selected, edit_index, edit_group;
    gboolean refreshing, editing, right, keys_right, collapsed;
} TioDeck;
const char *tio_deck_tr(TioDeck *d, const char *id);
void tio_deck_status(TioDeck *d, const char *text);
void tio_deck_rebuild(TioDeck *d);
void tio_deck_file(GtkButton *button, gpointer data);
gboolean tio_deck_commit(TioDeck *d, GPtrArray *old);
