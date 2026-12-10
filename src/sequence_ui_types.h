/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

/* Both backends provide their session type as TioTab. */
typedef struct {
    GtkEntry *payload;
    GtkDropDown *mode, *ending, *crc;
    GtkSpinButton *delay;
    GtkWidget *box;
} SequenceRow;

typedef struct {
    TioTab *tab;
    GtkWidget *window;
    GtkEntry *name;
    GtkDropDown *saved;
    GtkBox *rows_box;
    GPtrArray *rows;
    GtkCheckButton *loop;
    GtkLabel *status;
    GtkButton *pause;
    guint timer;
} SequenceEditor;
