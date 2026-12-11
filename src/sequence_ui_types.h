/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

/* Both backends provide their session type as TioTab. */
typedef struct {
    GtkEntry *payload, *expect;
    GtkDropDown *mode, *ending, *crc, *expect_mode, *timeout_action;
    GtkSpinButton *delay, *timeout;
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
    GtkSpinButton *repeat;
    GtkLabel *status;
    GtkButton *pause;
    guint timer;
} SequenceEditor;
