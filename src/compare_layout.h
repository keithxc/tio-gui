/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

/* Both backends already refresh their comparison at 4 Hz. Reuse that update
 * to stack the two live log views when a pair of 44-column excerpts no longer
 * fits. Retain the paned widget so each buffer, selection and scrollbar lives
 * through a resize and the split remains draggable in either orientation. */
static inline void tio_compare_update_layout(GtkPaned *paned)
{
    GtkWidget *widget = GTK_WIDGET(paned);
    int width = gtk_widget_get_width(widget);
    if (width <= 0) return;
    PangoContext *context = gtk_widget_get_pango_context(widget);
    PangoFontMetrics *metrics = pango_context_get_metrics(context, NULL, NULL);
    int column = PANGO_PIXELS_CEIL(pango_font_metrics_get_approximate_digit_width(metrics));
    pango_font_metrics_unref(metrics);
    GtkOrientation direction = width >= 2 * 44 * MAX(1, column)
        ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL;
    if (gtk_orientable_get_orientation(GTK_ORIENTABLE(paned)) == direction) return;
    gtk_orientable_set_orientation(GTK_ORIENTABLE(paned), direction);
    gtk_paned_set_position(paned, -1);
}
