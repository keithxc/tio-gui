/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

/* Included at the old binding block in workspace_ui.h. No Tab-owned pointers
 * escape into GTK. A callback keeps its binding alive across synchronous GTK
 * notifications, which may replace the adjustment or rebind this widget. */
typedef struct {
    guint refs;
    GtkScrolledWindow *scroll; /* borrowed; callbacks hold the widget */
    GtkCheckButton *follow;
    GtkAdjustment *adjustment;
    gulong value_id, bounds_id;
    guint follow_idle;
    gboolean scrolling, pointer_down;
} TioScrollBind;

static inline TioScrollBind *tio_ui_scroll_ref(TioScrollBind *b)
{ if (b) ++b->refs; return b; }
static inline void tio_ui_scroll_unref(gpointer data)
{
    TioScrollBind *b = data;
    if (--b->refs) return;
    g_clear_handle_id(&b->follow_idle, g_source_remove);
    if (b->value_id && g_signal_handler_is_connected(b->adjustment, b->value_id)) g_signal_handler_disconnect(b->adjustment, b->value_id);
    if (b->bounds_id && g_signal_handler_is_connected(b->adjustment, b->bounds_id)) g_signal_handler_disconnect(b->adjustment, b->bounds_id);
    g_clear_object(&b->adjustment);
    g_clear_object(&b->follow);
    g_free(b);
}
static inline TioScrollBind *tio_ui_scroll_binding(gpointer scroll)
{ return g_object_get_data(G_OBJECT(scroll), "tio-scroll-bind"); }
static inline gboolean tio_ui_scroll_current(TioScrollBind *b)
{
    return tio_ui_scroll_binding(b->scroll) == b && b->adjustment ==
        gtk_scrolled_window_get_vadjustment(b->scroll);
}
static inline gboolean tio_ui_scroll_selection(TioScrollBind *b)
{
    GtkWidget *child = gtk_scrolled_window_get_child(b->scroll);
    return GTK_IS_TEXT_VIEW(child) && gtk_text_buffer_get_has_selection(
        gtk_text_view_get_buffer(GTK_TEXT_VIEW(child)));
}
static inline gboolean tio_ui_console_pointer_down(GtkScrolledWindow *scroll)
{
    TioScrollBind *b = tio_ui_scroll_binding(scroll);
    return b && b->pointer_down;
}
static inline void tio_ui_console_scroll_to_bottom(GtkScrolledWindow *scroll)
{
    TioScrollBind *b = tio_ui_scroll_ref(tio_ui_scroll_binding(scroll));
    if (!b) return;
    if (tio_ui_scroll_current(b) && !b->scrolling && !b->pointer_down &&
        !tio_ui_scroll_selection(b)) {
        /* The setter emits signals; neither b nor adjustment may be borrowed. */
        GtkAdjustment *a = g_object_ref(b->adjustment);
        b->scrolling = TRUE;
        gtk_adjustment_set_value(a, MAX(gtk_adjustment_get_lower(a),
            gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a)));
        b->scrolling = FALSE;
        g_object_unref(a);
    }
    tio_ui_scroll_unref(b);
}
static inline void tio_ui_scroll_vadj_changed(GtkAdjustment *a, gpointer data)
{
    TioScrollBind *b = tio_ui_scroll_ref(tio_ui_scroll_binding(data));
    if (!b) return;
    if (tio_ui_scroll_current(b) && a == b->adjustment && !b->scrolling) {
        gboolean bottom = gtk_adjustment_get_value(a) >= MAX(gtk_adjustment_get_lower(a),
            gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a)) - 1.5;
        if (b->pointer_down && !bottom)
            gtk_check_button_set_active(b->follow, FALSE);
        else if (!b->pointer_down && bottom && !tio_ui_scroll_selection(b))
            gtk_check_button_set_active(b->follow, TRUE);
    }
    tio_ui_scroll_unref(b);
}
static inline gboolean tio_ui_scroll_follow_idle(gpointer data)
{
    TioScrollBind *b = data;
    b->follow_idle = 0;
    g_autoptr(GtkScrolledWindow) scroll = g_object_ref(b->scroll);
    if (tio_ui_scroll_current(b) && gtk_widget_get_mapped(GTK_WIDGET(scroll)) &&
        gtk_check_button_get_active(b->follow))
        tio_ui_console_scroll_to_bottom(scroll);
    return G_SOURCE_REMOVE;
}
static inline void tio_ui_scroll_vadj_bounds(GtkAdjustment *a, gpointer data)
{
    TioScrollBind *b = tio_ui_scroll_binding(data);
    /* GtkTextView can update bounds while it lays out or paints. Scrolling
     * there invalidates the scrollbar partway through that very frame. */
    if (b && a == b->adjustment && !b->follow_idle && !b->pointer_down &&
        gtk_widget_get_mapped(GTK_WIDGET(data)) && gtk_check_button_get_active(b->follow) &&
        gtk_adjustment_get_value(a) < gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a))
        b->follow_idle = g_idle_add(tio_ui_scroll_follow_idle, b);
}
static inline void tio_ui_scroll_adjustment(GObject *obj, GParamSpec *pspec, gpointer data)
{
    (void)pspec; (void)data;
    TioScrollBind *b = tio_ui_scroll_ref(tio_ui_scroll_binding(obj));
    if (!b) return;
    GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(b->scroll);
    if (a != b->adjustment) {
        g_clear_handle_id(&b->follow_idle, g_source_remove);
        if (b->value_id && g_signal_handler_is_connected(b->adjustment, b->value_id)) g_signal_handler_disconnect(b->adjustment, b->value_id);
        if (b->bounds_id && g_signal_handler_is_connected(b->adjustment, b->bounds_id)) g_signal_handler_disconnect(b->adjustment, b->bounds_id);
        g_set_object(&b->adjustment, a);
        b->value_id = g_signal_connect_object(a, "value-changed", G_CALLBACK(tio_ui_scroll_vadj_changed), obj, 0);
        b->bounds_id = g_signal_connect_object(a, "changed", G_CALLBACK(tio_ui_scroll_vadj_bounds), obj, 0);
    }
    tio_ui_scroll_unref(b);
}
static inline void tio_ui_scroll_pressed(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
    (void)g; (void)n; (void)x; (void)y;
    TioScrollBind *b = tio_ui_scroll_binding(data);
    if (b) {
        b->pointer_down = TRUE;
        g_clear_handle_id(&b->follow_idle, g_source_remove);
    }
}
static inline void tio_ui_scroll_finish(gpointer data, gboolean released)
{
    TioScrollBind *b = tio_ui_scroll_ref(tio_ui_scroll_binding(data));
    if (!b) return;
    gboolean was_down = b->pointer_down;
    b->pointer_down = FALSE;
    /* Cancellation never snaps the selection/viewport to the bottom. */
    if (released && was_down) {
        if (gtk_check_button_get_active(b->follow))
            tio_ui_console_scroll_to_bottom(b->scroll);
        else tio_ui_scroll_vadj_changed(b->adjustment, data);
    }
    tio_ui_scroll_unref(b);
}
static inline void tio_ui_scroll_released(GtkGestureClick *g, int n, double x, double y, gpointer data)
{ (void)g; (void)n; (void)x; (void)y; tio_ui_scroll_finish(data, TRUE); }
static inline void tio_ui_scroll_cancel(GtkGesture *g, GdkEventSequence *s, gpointer data)
{ (void)g; (void)s; tio_ui_scroll_finish(data, FALSE); }
static inline void tio_ui_scroll_unpaired(GtkGestureClick *g, double x, double y, guint button,
                                          GdkEventSequence *s, gpointer data)
{ (void)g; (void)x; (void)y; (void)s; if (button == GDK_BUTTON_PRIMARY) tio_ui_scroll_finish(data, TRUE); }
static inline void tio_ui_scroll_unmap(GtkWidget *w, gpointer data)
{
    (void)data;
    TioScrollBind *b = tio_ui_scroll_binding(w);
    if (b) g_clear_handle_id(&b->follow_idle, g_source_remove);
    tio_ui_scroll_finish(w, FALSE);
}

static inline GtkGesture *tio_ui_scroll_gesture(GtkWidget *surface, GtkScrolledWindow *scroll)
{
    GtkGesture *press = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(press), GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(press), GTK_PHASE_CAPTURE);
    g_signal_connect_object(press, "pressed", G_CALLBACK(tio_ui_scroll_pressed), scroll, 0);
    g_signal_connect_object(press, "released", G_CALLBACK(tio_ui_scroll_released), scroll, 0);
    /* stopped is a click-count timeout/distance threshold, NOT release. */
    g_signal_connect_object(press, "cancel", G_CALLBACK(tio_ui_scroll_cancel), scroll, 0);
    g_signal_connect_object(press, "unpaired-release", G_CALLBACK(tio_ui_scroll_unpaired), scroll, 0);
    gtk_widget_add_controller(surface, GTK_EVENT_CONTROLLER(press));
    return press;
}

static inline void tio_ui_bind_console_scroll(GtkScrolledWindow *scroll, GtkCheckButton *follow)
{
    TioScrollBind *old = tio_ui_scroll_binding(scroll);
    if (old && old->follow == follow) return;
    TioScrollBind *b = g_new0(TioScrollBind, 1);
    b->refs = 1; b->scroll = scroll; b->follow = g_object_ref(follow);
    g_object_set_data_full(G_OBJECT(scroll), "tio-scroll-bind", b, tio_ui_scroll_unref);
    /* Controllers belong to the widget, not to any individual binding. */
    if (!g_object_get_data(G_OBJECT(scroll), "tio-scroll-controller")) {
        GtkGesture *press = tio_ui_scroll_gesture(GTK_WIDGET(scroll), scroll);
        g_object_set_data_full(G_OBJECT(scroll), "tio-scroll-controller", g_object_ref(press), g_object_unref);
        g_signal_connect(scroll, "notify::vadjustment", G_CALLBACK(tio_ui_scroll_adjustment), NULL);
        g_signal_connect(scroll, "unmap", G_CALLBACK(tio_ui_scroll_unmap), NULL);
    }
    tio_ui_scroll_adjustment(G_OBJECT(scroll), NULL, NULL);
    gtk_scrolled_window_set_policy(scroll, GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
}
