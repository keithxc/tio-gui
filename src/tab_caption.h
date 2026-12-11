/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

/* GtkNotebook can ask for an unconstrained caption height. Measure at the
 * same bounded natural width used during allocation, so that this request
 * includes every wrapped line even when for_size is -1. */
static inline GtkSizeRequestMode tio_tab_caption_request_mode(GtkWidget *widget)
{
    (void)widget;
    return GTK_SIZE_REQUEST_CONSTANT_SIZE;
}

static inline GtkWidget *tio_tab_caption_child(GtkWidget *widget)
{
    GtkWidget *child = gtk_widget_get_first_child(widget);
    return child && gtk_widget_should_layout(child) ? child : NULL;
}

static inline int tio_tab_caption_width(GtkWidget *child)
{
    int minimum, natural;
    gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1,
                       &minimum, &natural, NULL, NULL);
    return MAX(minimum, natural);
}

static inline void tio_tab_caption_measure(GtkWidget *widget, GtkOrientation orientation,
                                           int for_size, int *minimum, int *natural,
                                           int *min_baseline, int *nat_baseline)
{
    (void)for_size;
    GtkWidget *child = tio_tab_caption_child(widget);
    int size = 0;
    if (child) {
        int width = tio_tab_caption_width(child);
        if (orientation == GTK_ORIENTATION_HORIZONTAL) {
            size = width;
        } else {
            int child_minimum, child_natural;
            gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, width,
                               &child_minimum, &child_natural, NULL, NULL);
            size = MAX(child_minimum, child_natural);
        }
    }
    *minimum = *natural = size;
    if (min_baseline) *min_baseline = -1;
    if (nat_baseline) *nat_baseline = -1;
}

static inline void tio_tab_caption_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)baseline;
    GtkWidget *child = tio_tab_caption_child(widget);
    if (!child) return;
    int child_width = tio_tab_caption_width(child);
    /* Keep the measured line count when an expanding notebook gives the tab
     * extra width. The actual label, its controllers and accessibility remain. */
    GtkAllocation bounds = {(width - child_width) / 2, 0, child_width, height};
    gtk_widget_size_allocate(child, &bounds, -1);
}

static inline GtkWidget *tio_ui_tab_caption(GtkLabel *label)
{
    gtk_label_set_ellipsize(label, PANGO_ELLIPSIZE_NONE);
    gtk_label_set_wrap(label, TRUE);
    gtk_label_set_wrap_mode(label, PANGO_WRAP_WORD_CHAR);
    gtk_label_set_single_line_mode(label, FALSE);
    gtk_label_set_lines(label, -1);
    gtk_label_set_width_chars(label, 10);
    gtk_label_set_max_width_chars(label, 32);

    GtkWidget *caption = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_layout_manager(caption,
        gtk_custom_layout_new(tio_tab_caption_request_mode,
                              tio_tab_caption_measure, tio_tab_caption_allocate));
    gtk_box_append(GTK_BOX(caption), GTK_WIDGET(label));
    return caption;
}
