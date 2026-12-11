/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include "ui_adaptive_controls.h"

/* Dialog action banks keep each control's natural size and wrap as units. */
static inline GtkWidget *tio_dialog_bank(void)
{
    return tio_adaptive_wrap_box_new(6);
}

static inline void tio_dialog_bank_append(GtkWidget *bank, GtkWidget *control)
{
    gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(control, GTK_ALIGN_START);
    tio_adaptive_wrap_box_append(bank, control);
}

static inline void tio_dialog_wrap(GtkLabel *label)
{
    tio_adaptive_label_configure(label);
    gtk_label_set_xalign(label, 0);
}

/* Reflow at the window's width and scroll vertically when localized controls
 * need more height. The toplevel's minimum height stays independent of the
 * number of wrapped lines, including during native WM size negotiation. */
static inline void tio_dialog_scroll_content(GtkWindow *window, GtkWidget *content)
{
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), content);
    gtk_window_set_child(window, scroll);
}
