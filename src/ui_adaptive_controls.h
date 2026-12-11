/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

G_BEGIN_DECLS

/* GtkBox-compatible rows: append/remove through GtkBox, but do not use the
 * GtkBoxLayout-specific orientation or spacing setters after construction. */
GtkWidget *tio_adaptive_wrap_box_new(int gap);
void tio_adaptive_wrap_box_append(GtkWidget *box, GtkWidget *child);

/* Only unbounded device/file paths may ellipsize. The model, selection,
 * expression, factories, search and application callbacks remain untouched. */
void tio_adaptive_dropdown_configure(GtkDropDown *dropdown, gboolean path);

/* Wrapping prose has its real intrinsic minimum, without width-chars floors
 * or ellipsization. Text, markup, attributes and mnemonic bindings survive. */
void tio_adaptive_label_configure(GtkLabel *label);

/* Choose a monitor-bounded initial natural size; retain user resizing. If an
 * indivisible child cannot fit, expose it through a scrolling viewport. */
void tio_adaptive_window_clamp_min(GtkWindow *window);

G_END_DECLS
