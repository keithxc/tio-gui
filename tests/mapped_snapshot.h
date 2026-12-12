/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef TIO_TEST_MAPPED_SNAPSHOT_H
#define TIO_TEST_MAPPED_SNAPSHOT_H

#include <gtk/gtk.h>

/* Caller checks that target is mapped. Returns an owned node, or NULL.
 * Optional dimensions describe the last snapshot attempt. */
static GskRenderNode *tio_test_mapped_snapshot(GtkWidget *target, int *width_out, int *height_out)
{
    g_autoptr(GdkPaintable) paintable = gtk_widget_paintable_new(target);
    g_autoptr(GskRenderNode) node = NULL;
    int width = 0, height = 0;
    const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
    /* A newly mapped widget can acquire its backing node after allocation.
     * Retry after a real frame, within the original one-second deadline. */
    while (gtk_widget_get_mapped(target) && g_get_monotonic_time() < deadline) {
        width = gtk_widget_get_width(target); height = gtk_widget_get_height(target);
        g_assert_cmpint(width, >, 0); g_assert_cmpint(height, >, 0);
        GtkSnapshot *snapshot = gtk_snapshot_new();
        gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), width, height);
        node = gtk_snapshot_free_to_node(snapshot);
        if (node) break;
        GdkFrameClock *target_clock = gtk_widget_get_frame_clock(target);
        if (!target_clock) break;
        g_autoptr(GdkFrameClock) clock = g_object_ref(target_clock);
        gint64 frame = gdk_frame_clock_get_frame_counter(clock);
        gtk_widget_queue_draw(target);
        while (gtk_widget_get_mapped(target) && gdk_frame_clock_get_frame_counter(clock) == frame &&
               g_get_monotonic_time() < deadline) {
            g_main_context_iteration(NULL, FALSE);
            g_usleep(500);
        }
    }
    if (width_out) *width_out = width;
    if (height_out) *height_out = height;
    return g_steal_pointer(&node);
}

#endif
