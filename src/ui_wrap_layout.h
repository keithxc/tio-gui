/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

/* A height-for-width layout for existing GtkBox rows. Children stay in GTK
 * order (including focus and accessibility order); no reparenting or resize
 * callbacks are needed when a translation, device name or counter changes.
 * Append/remove through GtkBox as usual; configure this layout through these
 * helpers, rather than GtkBox's GtkBoxLayout-specific spacing/orientation API. */
static inline GtkSizeRequestMode tio_wrap_request_mode(GtkWidget *widget)
{
    (void)widget;
    return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static inline int tio_wrap_spacing(GtkWidget *widget)
{
    return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "tio-wrap-spacing"));
}

/* Use a common height for all lines, measured before distributing expansion.
 * This bounds every child's request and makes total height non-increasing as
 * width grows. Summing greedy lines' individual heights can instead grow when
 * a tall child moves to the preceding line, breaking GTK's HfW contract. */
static inline int tio_wrap_child_width(GtkWidget *child, int width)
{
    int minimum, natural;
    gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural, NULL, NULL);
    /* A nested wrap row or prose label can request more height at a narrow
     * width. Atomic controls such as action buttons require their full width. */
    if (gtk_widget_get_request_mode(child) == GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH)
        return MAX(minimum, MIN(natural, width));
    return natural;
}

static inline int tio_wrap_lines(GtkWidget *widget, int width, gboolean allocate)
{
    int spacing = tio_wrap_spacing(widget), y = 0;
    int line_height = 0;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        if (!gtk_widget_should_layout(child)) continue;
        int minimum, natural;
        gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, tio_wrap_child_width(child, width),
                           &minimum, &natural, NULL, NULL);
        line_height = MAX(line_height, natural);
    }
    GtkWidget *first = gtk_widget_get_first_child(widget);
    while (first) {
        if (!gtk_widget_should_layout(first)) { first = gtk_widget_get_next_sibling(first); continue; }
        int used = 0, count = 0, expands = 0;
        GtkWidget *end = first;
        for (; end; end = gtk_widget_get_next_sibling(end)) {
            if (!gtk_widget_should_layout(end)) continue;
            int child_width = tio_wrap_child_width(end, width);
            if (count && used + spacing + child_width > width) break;
            used += (count ? spacing : 0) + child_width;
            count++;
            if (gtk_widget_compute_expand(end, GTK_ORIENTATION_HORIZONTAL)) expands++;
        }
        if (allocate) {
            int x = 0, remaining = MAX(0, width - used), expand_left = expands;
            for (GtkWidget *child = first; child != end; child = gtk_widget_get_next_sibling(child)) {
                if (!gtk_widget_should_layout(child)) continue;
                int child_width = tio_wrap_child_width(child, width);
                if (gtk_widget_compute_expand(child, GTK_ORIENTATION_HORIZONTAL)) {
                    int extra = remaining / expand_left--;
                    child_width += extra; remaining -= extra;
                }
                int child_x = gtk_widget_get_direction(widget) == GTK_TEXT_DIR_RTL ? width - x - child_width : x;
                GtkAllocation bounds = {child_x, y, child_width, line_height};
                gtk_widget_size_allocate(child, &bounds, -1);
                x += child_width + spacing;
            }
        }
        y += line_height;
        first = end;
        while (first && !gtk_widget_should_layout(first)) first = gtk_widget_get_next_sibling(first);
        if (first) y += spacing;
    }
    return y;
}

static inline void tio_wrap_measure(GtkWidget *widget, GtkOrientation orientation,
                                    int for_size, int *minimum, int *natural, int *min_baseline, int *nat_baseline)
{
    int min_width = 0, nat_width = 0, count = 0, spacing = tio_wrap_spacing(widget);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        if (!gtk_widget_should_layout(child)) continue;
        int child_min, child_nat;
        gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, &child_min, &child_nat, NULL, NULL);
        int full_min = gtk_widget_get_request_mode(child) == GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH
            ? child_min : child_nat;
        min_width = MAX(min_width, full_min);
        nat_width += (count++ ? spacing : 0) + child_nat;
    }
    if (orientation == GTK_ORIENTATION_HORIZONTAL) {
        /* GTK also asks width-for-height questions of HfW widgets. Return the
         * inverse of the same line calculation, rather than claiming that a
         * multi-line minimum width fits into a single-line height. */
        if (for_size >= 0) {
            int low = min_width, high = nat_width;
            while (low < high) {
                int mid = low + (high - low) / 2;
                if (tio_wrap_lines(widget, mid, FALSE) <= for_size) high = mid;
                else low = mid + 1;
            }
            min_width = low;
        }
        *minimum = min_width; *natural = MAX(min_width, nat_width);
    }
    else if (for_size >= 0) {
        *minimum = *natural = tio_wrap_lines(widget, for_size, FALSE);
    } else {
        /* The unconstrained minimum must hold even if a parent gives an
         * expanding child more than its natural width, unwrapping its text. */
        int min_height = 0;
        for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
            if (!gtk_widget_should_layout(child)) continue;
            int child_min;
            int child_width = tio_wrap_child_width(child, G_MAXINT);
            gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, child_width, &child_min, NULL, NULL, NULL);
            min_height = MAX(min_height, child_min);
        }
        *minimum = min_height;
        *natural = MAX(min_height, tio_wrap_lines(widget, nat_width, FALSE));
    }
    if (min_baseline) *min_baseline = -1;
    if (nat_baseline) *nat_baseline = -1;
}

static inline void tio_wrap_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)height; (void)baseline;
    tio_wrap_lines(widget, width, TRUE);
}

static inline void tio_ui_wrap(GtkWidget *row, int spacing)
{
    g_object_set_data(G_OBJECT(row), "tio-wrap-spacing", GINT_TO_POINTER(MAX(0, spacing)));
    gtk_widget_set_layout_manager(row,
        gtk_custom_layout_new(tio_wrap_request_mode, tio_wrap_measure, tio_wrap_allocate));
}

static inline GtkWidget *tio_ui_wrap_row(int spacing)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, spacing);
    gtk_widget_add_css_class(row, "compact-controls");
    tio_ui_wrap(row, spacing);
    return row;
}

static inline void tio_ui_wrap_label(GtkLabel *label, int natural_chars)
{
    gtk_label_set_ellipsize(label, PANGO_ELLIPSIZE_NONE);
    gtk_label_set_wrap(label, TRUE);
    gtk_label_set_wrap_mode(label, PANGO_WRAP_WORD_CHAR);
    /* width-chars is a minimum, and must not defeat character wrapping.
     * max-width-chars only provides an optional natural-size hint. */
    gtk_label_set_width_chars(label, -1);
    gtk_label_set_max_width_chars(label, natural_chars > 0 ? natural_chars : -1);
    gtk_label_set_single_line_mode(label, FALSE);
}

/* Keep a caption beside its control when the surrounding row wraps. */
static inline GtkWidget *tio_ui_control_pair(GtkWidget *row, GtkWidget *label, GtkWidget *control)
{
    GtkWidget *pair = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    if (label) gtk_box_append(GTK_BOX(pair), label);
    gtk_box_append(GTK_BOX(pair), control);
    gtk_box_append(GTK_BOX(row), pair);
    return pair;
}
