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

static inline int tio_wrap_lines(GtkWidget *widget, int width, int height, gboolean allocate, int *natural_out)
{
    int spacing = tio_wrap_spacing(widget);
    int min_line = 0, nat_line = 0;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        if (!gtk_widget_should_layout(child)) continue;
        int minimum, natural;
        gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, tio_wrap_child_width(child, width),
                           &minimum, &natural, NULL, NULL);
        min_line = MAX(min_line, minimum);
        nat_line = MAX(nat_line, MAX(minimum, natural));
    }
    int rows = 0;
    for (GtkWidget *first = gtk_widget_get_first_child(widget); first; ) {
        if (!gtk_widget_should_layout(first)) { first = gtk_widget_get_next_sibling(first); continue; }
        int used = 0, count = 0;
        GtkWidget *end = first;
        for (; end; end = gtk_widget_get_next_sibling(end)) {
            if (!gtk_widget_should_layout(end)) continue;
            int child_width = tio_wrap_child_width(end, width);
            if (count && used + spacing + child_width > width) break;
            used += (count ? spacing : 0) + child_width;
            count++;
        }
        rows++;
        first = end;
        while (first && !gtk_widget_should_layout(first)) first = gtk_widget_get_next_sibling(first);
    }
    int total_min = rows ? rows * min_line + (rows - 1) * spacing : 0;
    int total_nat = rows ? rows * nat_line + (rows - 1) * spacing : 0;
    if (natural_out) *natural_out = MAX(total_min, total_nat);
    if (!allocate || !rows) return total_min;

    int available = MAX(0, height - (rows - 1) * spacing);
    int line_height = CLAMP(available / rows, min_line, nat_line);
    int y = 0;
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
        int x = 0, remaining = MAX(0, width - used), expand_left = expands;
        for (GtkWidget *child = first; child != end; child = gtk_widget_get_next_sibling(child)) {
            if (!gtk_widget_should_layout(child)) continue;
            int child_width = tio_wrap_child_width(child, width);
            if (gtk_widget_compute_expand(child, GTK_ORIENTATION_HORIZONTAL)) {
                int extra = remaining / expand_left--;
                child_width += extra; remaining -= extra;
            }
            int child_x = gtk_widget_get_direction(widget) == GTK_TEXT_DIR_RTL ? width - x - child_width : x;
            int child_height = line_height, child_y = y;
            GtkAlign valign = gtk_widget_get_valign(child);
            if (valign != GTK_ALIGN_FILL) {
                int cmin = 0, cnat = 0;
                gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, child_width, &cmin, &cnat, NULL, NULL);
                child_height = CLAMP(cnat, cmin, line_height);
                if (valign == GTK_ALIGN_CENTER) child_y += (line_height - child_height) / 2;
                else if (valign == GTK_ALIGN_END) child_y += line_height - child_height;
            }
            GtkAllocation bounds = {child_x, child_y, child_width, child_height};
            gtk_widget_size_allocate(child, &bounds, -1);
            x += child_width + spacing;
        }
        y += line_height;
        first = end;
        while (first && !gtk_widget_should_layout(first)) first = gtk_widget_get_next_sibling(first);
        if (first) y += spacing;
    }
    return total_min;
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
                if (tio_wrap_lines(widget, mid, 0, FALSE, NULL) <= for_size) high = mid;
                else low = mid + 1;
            }
            min_width = low;
        }
        *minimum = min_width; *natural = MAX(min_width, nat_width);
    }
    else if (for_size >= 0) {
        *minimum = tio_wrap_lines(widget, for_size, 0, FALSE, natural);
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
        int nat_height = 0;
        tio_wrap_lines(widget, nat_width, 0, FALSE, &nat_height);
        *natural = MAX(min_height, nat_height);
    }
    if (min_baseline) *min_baseline = -1;
    if (nat_baseline) *nat_baseline = -1;
}

static inline void tio_wrap_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    (void)baseline;
    tio_wrap_lines(widget, width, height, TRUE, NULL);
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

/* gtk_check_button_new_with_label stores an internal GtkLabel rather than
 * setting the custom child property, so walk its widget children to wrap it. */
static inline void tio_ui_wrap_check(GtkCheckButton *check, int natural_chars)
{
    for (GtkWidget *c = gtk_widget_get_first_child(GTK_WIDGET(check)); c;
         c = gtk_widget_get_next_sibling(c)) {
        if (GTK_IS_LABEL(c)) {
            tio_ui_wrap_label(GTK_LABEL(c), natural_chars);
            gtk_label_set_xalign(GTK_LABEL(c), 0.0f);
        }
    }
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

static inline void tio_clamp_measure(GtkWidget *widget, GtkOrientation orientation,
                                     int for_size, int *minimum, int *natural,
                                     int *min_baseline, int *nat_baseline)
{
    GtkWidget *child = gtk_widget_get_first_child(widget);
    int cap = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "tio-clamp-width"));
    int cmin = 0, cnat = 0;
    if (child && gtk_widget_should_layout(child)) {
        if (orientation == GTK_ORIENTATION_HORIZONTAL) {
            gtk_widget_measure(child, orientation, for_size, &cmin, &cnat, NULL, NULL);
            if (cap > 0) cnat = MAX(cmin, MIN(cnat, cap));
        } else if (for_size >= 0) {
            gtk_widget_measure(child, orientation, for_size, &cmin, &cnat, NULL, NULL);
        } else {
            int wmin = 0, wnat = 0;
            gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, &wmin, &wnat, NULL, NULL);
            int target_w = cap > 0 ? MAX(wmin, MIN(wnat, cap)) : wnat;
            gtk_widget_measure(child, orientation, -1, &cmin, &cnat, NULL, NULL);
            int cap_min = 0, cap_nat = 0;
            gtk_widget_measure(child, orientation, target_w, &cap_min, &cap_nat, NULL, NULL);
            cnat = MAX(cmin, MAX(cnat, cap_nat));
        }
    }
    *minimum = cmin; *natural = MAX(cmin, cnat);
    if (min_baseline) *min_baseline = -1;
    if (nat_baseline) *nat_baseline = -1;
}

static inline void tio_clamp_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    GtkWidget *child = gtk_widget_get_first_child(widget);
    if (child && gtk_widget_should_layout(child)) {
        GtkAllocation bounds = {0, 0, width, height};
        gtk_widget_size_allocate(child, &bounds, baseline);
    }
}

/* Cap natural width for scrolled popovers so wrapping rows and labels wrap
 * cleanly inside the viewport without triggering horizontal scrollbars. */
static inline GtkWidget *tio_ui_clamp_width(GtkWidget *child, int max_width)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    g_object_set_data(G_OBJECT(box), "tio-clamp-width", GINT_TO_POINTER(MAX(1, max_width)));
    gtk_widget_set_layout_manager(box,
        gtk_custom_layout_new(tio_wrap_request_mode, tio_clamp_measure, tio_clamp_allocate));
    gtk_box_append(GTK_BOX(box), child);
    return box;
}
