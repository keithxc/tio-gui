/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

/* A vertical GtkBox whose unconstrained height is measured at each child's
 * natural width. GtkBoxLayout instead uses minimum widths, which can make a
 * wrapped label's unconstrained minimum taller than its constrained request.
 * Keep GtkBox child/focus order and append/remove APIs, as with ui_wrap_layout.h.
 * Set spacing here, not through GtkBox's GtkBoxLayout-specific API. */
static inline GtkSizeRequestMode tio_vertical_request_mode(GtkWidget *widget)
{
    (void)widget;
    return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static inline int tio_vertical_spacing(GtkWidget *widget)
{
    return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "tio-vertical-spacing"));
}

static inline int tio_vertical_child_width(GtkWidget *child, int width)
{
    int minimum, natural;
    gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1,
                       &minimum, &natural, NULL, NULL);
    if (width < 0) return natural;
    /* size_allocate applies non-FILL alignment itself. Measure at the width
     * it will actually give the child, including GTK-managed child margins. */
    if (gtk_widget_get_halign(child) != GTK_ALIGN_FILL)
        width = MIN(width, natural);
    return MAX(minimum, width);
}

static inline int tio_vertical_height(GtkWidget *widget, int width, int *natural)
{
    int min_size = 0, nat_size = 0, count = 0;
    int spacing = tio_vertical_spacing(widget);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child)) {
        if (!gtk_widget_should_layout(child)) continue;
        int child_min, child_nat;
        gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL,
                           tio_vertical_child_width(child, width),
                           &child_min, &child_nat, NULL, NULL);
        min_size += (count ? spacing : 0) + child_min;
        nat_size += (count ? spacing : 0) + child_nat;
        count++;
    }
    if (natural) *natural = MAX(min_size, nat_size);
    return min_size;
}

static inline void tio_vertical_measure(GtkWidget *widget, GtkOrientation orientation,
                                        int for_size, int *minimum, int *natural,
                                        int *min_baseline, int *nat_baseline)
{
    if (orientation == GTK_ORIENTATION_VERTICAL) {
        *minimum = tio_vertical_height(widget, for_size, natural);
    } else {
        int min_width = 0, nat_width = 0;
        for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
             child = gtk_widget_get_next_sibling(child)) {
            if (!gtk_widget_should_layout(child)) continue;
            int child_min, child_nat;
            gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1,
                               &child_min, &child_nat, NULL, NULL);
            min_width = MAX(min_width, child_min);
            nat_width = MAX(nat_width, child_nat);
        }
        /* GTK asks inverse requests even for HfW widgets. Find the first
         * width whose forward minimum height fits the requested height. */
        if (for_size >= 0) {
            int low = min_width, high = nat_width;
            while (low < high) {
                int mid = low + (high - low) / 2;
                if (tio_vertical_height(widget, mid, NULL) <= for_size) high = mid;
                else low = mid + 1;
            }
            min_width = low;
        }
        *minimum = min_width;
        *natural = MAX(min_width, nat_width);
    }
    if (min_baseline) *min_baseline = -1;
    if (nat_baseline) *nat_baseline = -1;
}

static inline void tio_vertical_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)baseline;
    int count = 0, expands = 0, spacing = tio_vertical_spacing(widget);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child)) {
        if (!gtk_widget_should_layout(child)) continue;
        count++;
        if (gtk_widget_compute_expand(child, GTK_ORIENTATION_VERTICAL)) expands++;
    }
    if (!count) return;
    GtkRequestedSize *sizes = g_new0(GtkRequestedSize, count);
    int used = (count - 1) * spacing, index = 0;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child)) {
        if (!gtk_widget_should_layout(child)) continue;
        sizes[index].data = child;
        gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL,
                           tio_vertical_child_width(child, width),
                           &sizes[index].minimum_size, &sizes[index].natural_size,
                           NULL, NULL);
        used += sizes[index++].minimum_size;
    }
    int remaining = gtk_distribute_natural_allocation(MAX(0, height - used), count, sizes);
    int y = 0;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child)) {
        if (!gtk_widget_should_layout(child)) continue;
        /* Keep widget order independently of the distributor's request order. */
        for (index = 0; index < count && sizes[index].data != child; index++) {}
        int child_height = sizes[index].minimum_size;
        if (gtk_widget_compute_expand(child, GTK_ORIENTATION_VERTICAL)) {
            int extra = remaining / expands--;
            child_height += extra;
            remaining -= extra;
        }
        /* GTK handles child margins, alignment, CSS padding and borders. */
        GtkAllocation bounds = {0, y, width, child_height};
        gtk_widget_size_allocate(child, &bounds, -1);
        y += child_height + spacing;
    }
    g_free(sizes);
}

static inline GtkWidget *tio_ui_vertical(int spacing)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, spacing);
    g_object_set_data(G_OBJECT(box), "tio-vertical-spacing", GINT_TO_POINTER(MAX(0, spacing)));
    gtk_widget_set_layout_manager(box,
        gtk_custom_layout_new(tio_vertical_request_mode, tio_vertical_measure,
                              tio_vertical_allocate));
    return box;
}
