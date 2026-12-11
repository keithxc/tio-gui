/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* A single-row bar which moves the actual controls into a popover when space
 * runs out. Larger priorities stay inline longer; ties favour earlier appends.
 * Inline and overflow controls retain append order and their visible property.
 * Controls must be unparented. The bar takes ownership, as GtkBox does.
 * Group a caption and its control in one widget to move them together.
 * Normal GTK main-thread rules apply. */
GtkWidget *tio_adaptive_bar_new(int spacing);
void tio_adaptive_bar_append(GtkWidget *bar, GtkWidget *control, int priority);

G_END_DECLS
