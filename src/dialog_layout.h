/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

/* Dialog action banks keep each control's natural size and wrap as units. */
static inline GtkWidget *tio_dialog_bank(void)
{
    GtkWidget *bank = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(bank), GTK_SELECTION_NONE);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(bank), FALSE);
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(bank), 1);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(bank), 12);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(bank), 6);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(bank), 6);
    return bank;
}

static inline void tio_dialog_bank_append(GtkWidget *bank, GtkWidget *control)
{
    gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(control, GTK_ALIGN_START);
    gtk_flow_box_insert(GTK_FLOW_BOX(bank), control, -1);
    GtkWidget *item = gtk_widget_get_parent(control);
    gtk_widget_set_focusable(item, FALSE);
}

static inline void tio_dialog_wrap(GtkLabel *label)
{
    gtk_label_set_wrap(label, TRUE);
    gtk_label_set_wrap_mode(label, PANGO_WRAP_WORD_CHAR);
    gtk_label_set_xalign(label, 0);
}
