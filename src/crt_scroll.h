/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

/* Wheel events on sibling rails do not bubble through GtkScrolledWindow. */
static inline gboolean tio_crt_rail_scroll(GtkEventControllerScroll *controller,
    double dx, double dy, GtkScrollbar *bar)
{
    GtkAdjustment *a = gtk_scrollbar_get_adjustment(bar);
    gboolean horizontal = gtk_orientable_get_orientation(GTK_ORIENTABLE(bar)) == GTK_ORIENTATION_HORIZONTAL;
    double delta = horizontal && dx ? dx : dy;
    if (gtk_event_controller_scroll_get_unit(controller) == GDK_SCROLL_UNIT_WHEEL)
        delta *= gtk_adjustment_get_step_increment(a) * 3;
    gtk_adjustment_set_value(a, gtk_adjustment_get_value(a) + delta);
    return TRUE;
}
static inline void tio_crt_rail_wheel(GtkWidget *bar)
{
    GtkEventController *wheel = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
    gtk_event_controller_set_propagation_phase(wheel, GTK_PHASE_CAPTURE);
    g_signal_connect_object(wheel, "scroll", G_CALLBACK(tio_crt_rail_scroll), bar, 0);
    gtk_widget_add_controller(bar, wheel);
}

/* GtkTextView can validate lines and change adjustments during snapshot. Paint
 * both real rails first, while their thumb allocation is current. Their next
 * allocation then follows the text geometry on the next frame. Keep the rails
 * stable while this page is shown; inactive stack pages consume no rail space.
 * Bind the properties as well as the initial adjustments so replacement cannot
 * leave either rail scrolling an obsolete adjustment. No display-owned signal
 * data or adjustment listeners survive a detached/retained scrolling widget. */
static inline GtkWidget *tio_crt_scroll_page(GtkScrolledWindow *scroll)
{
    GtkWidget *page = gtk_grid_new();
    GtkWidget *horizontal = gtk_scrollbar_new(GTK_ORIENTATION_HORIZONTAL,
        gtk_scrolled_window_get_hadjustment(scroll));
    GtkWidget *vertical = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL,
        gtk_scrolled_window_get_vadjustment(scroll));
    g_object_bind_property(scroll, "hadjustment", horizontal, "adjustment", G_BINDING_SYNC_CREATE);
    g_object_bind_property(scroll, "vadjustment", vertical, "adjustment", G_BINDING_SYNC_CREATE);
    tio_crt_rail_wheel(horizontal); tio_crt_rail_wheel(vertical);
    gtk_scrolled_window_set_policy(scroll, GTK_POLICY_EXTERNAL, GTK_POLICY_EXTERNAL);
    gtk_widget_set_hexpand(page, TRUE); gtk_widget_set_vexpand(page, TRUE);
    gtk_grid_attach(GTK_GRID(page), horizontal, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(page), vertical, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(page), GTK_WIDGET(scroll), 0, 0, 1, 1);
    return page;
}
