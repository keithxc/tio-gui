/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include <math.h>
#ifdef __APPLE__
#include "macos_window.h"
#endif

/* Cross-platform unified top-left macOS-style traffic-light controls.
 * macOS embeds real AppKit traffic lights via tio_macos_unified_titlebar();
 * Linux and Windows draw matching Red/Yellow/Green circular controls with
 * unison hover symbols, pressed darkening, and unfocused muted styling. */
typedef struct {
    GtkWindow *window;
    GtkWidget *area;
    gboolean hovered;
    int pressed_idx;
} TioTrafficLights;

static inline int tio_tl_hit_test(double x, double y, int height)
{
    static const double centers_x[3] = {12.0, 32.0, 52.0};
    double cy = height * 0.5;
    for (int i = 0; i < 3; i++) {
        double dx = x - centers_x[i], dy = y - cy;
        if (dx * dx + dy * dy <= 9.0 * 9.0) return i;
    }
    return -1;
}

static inline void tio_tl_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    (void)area; (void)width;
    TioTrafficLights *tl = data;
    static const double centers_x[3] = {12.0, 32.0, 52.0};
    static const double rgb[3][3] = {
        {1.000, 0.373, 0.341}, /* #FF5F57 Close */
        {0.996, 0.737, 0.180}, /* #FEBC2E Minimize */
        {0.157, 0.784, 0.251}, /* #28C840 Maximize / Restore */
    };
    gboolean active = tl->window && gtk_window_is_active(tl->window);
    double cy = height * 0.5;
    double r = 6.1;

    cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);
    for (int i = 0; i < 3; i++) {
        double cr_r, cr_g, cr_b, cr_a;
        if (active || tl->hovered) {
            double mul = (tl->pressed_idx == i) ? 0.80 : 1.0;
            cr_r = rgb[i][0] * mul; cr_g = rgb[i][1] * mul; cr_b = rgb[i][2] * mul; cr_a = 1.0;
        } else {
            cr_r = 0.52; cr_g = 0.53; cr_b = 0.55; cr_a = 0.44;
        }
        /* Subtle tactile upper-left sheen + solid disc */
        cairo_arc(cr, centers_x[i], cy, r, 0, 2.0 * G_PI);
        cairo_set_source_rgba(cr, cr_r, cr_g, cr_b, cr_a);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, (active || tl->hovered) ? 0.19 : 0.10);
        cairo_set_line_width(cr, 0.8);
        cairo_stroke(cr);

        if (active || tl->hovered) {
            cairo_arc(cr, centers_x[i], cy - 0.5, r - 0.9, G_PI * 1.15, G_PI * 1.85);
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.28);
            cairo_set_line_width(cr, 0.7);
            cairo_stroke(cr);
        }

        if (tl->hovered) {
            double cx = centers_x[i];
            cairo_set_source_rgba(cr, 0.22, 0.11, 0.05, 0.84);
            cairo_set_line_width(cr, 1.35);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            if (i == 0) {
                cairo_move_to(cr, cx - 2.4, cy - 2.4); cairo_line_to(cr, cx + 2.4, cy + 2.4);
                cairo_move_to(cr, cx + 2.4, cy - 2.4); cairo_line_to(cr, cx - 2.4, cy + 2.4);
            } else if (i == 1) {
                cairo_move_to(cr, cx - 3.0, cy); cairo_line_to(cr, cx + 3.0, cy);
            } else {
                cairo_move_to(cr, cx - 2.7, cy); cairo_line_to(cr, cx + 2.7, cy);
                cairo_move_to(cr, cx, cy - 2.7); cairo_line_to(cr, cx, cy + 2.7);
            }
            cairo_stroke(cr);
        }
    }
}

static inline void tio_tl_enter(GtkEventControllerMotion *c, double x, double y, gpointer data)
{
    (void)c; (void)x; (void)y;
    TioTrafficLights *tl = data; tl->hovered = TRUE; gtk_widget_queue_draw(tl->area);
}
static inline void tio_tl_leave(GtkEventControllerMotion *c, gpointer data)
{
    (void)c;
    TioTrafficLights *tl = data; tl->hovered = FALSE; tl->pressed_idx = -1; gtk_widget_queue_draw(tl->area);
}
static inline void tio_tl_pressed(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
    (void)n;
    TioTrafficLights *tl = data;
    tl->pressed_idx = tio_tl_hit_test(x, y, gtk_widget_get_height(tl->area));
    if (tl->pressed_idx >= 0) gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
    gtk_widget_queue_draw(tl->area);
}
static inline void tio_tl_released(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
    (void)g; (void)n;
    TioTrafficLights *tl = data;
    int released = tio_tl_hit_test(x, y, gtk_widget_get_height(tl->area));
    int act = (released == tl->pressed_idx) ? released : -1;
    tl->pressed_idx = -1;
    gtk_widget_queue_draw(tl->area);
    if (!tl->window || act < 0) return;
    if (act == 0) gtk_window_close(tl->window);
    else if (act == 1) gtk_window_minimize(tl->window);
    else if (act == 2) {
        if (gtk_window_is_maximized(tl->window)) gtk_window_unmaximize(tl->window);
        else gtk_window_maximize(tl->window);
    }
}
static inline void tio_tl_active_changed(GObject *obj, GParamSpec *pspec, gpointer data)
{
    (void)obj; (void)pspec;
    gtk_widget_queue_draw(GTK_WIDGET(data));
}

static inline GtkWidget *tio_ui_traffic_lights_new(GtkWindow *window)
{
    TioTrafficLights *tl = g_new0(TioTrafficLights, 1);
    tl->window = window; tl->pressed_idx = -1;
    GtkWidget *area = gtk_drawing_area_new();
    tl->area = area;
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), 66);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), 26);
    gtk_widget_set_valign(area, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(area, 4);
    gtk_widget_set_margin_end(area, 4);
    gtk_widget_add_css_class(area, "tio-traffic-lights");
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), tio_tl_draw, tl, g_free);

    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "enter", G_CALLBACK(tio_tl_enter), tl);
    g_signal_connect(motion, "leave", G_CALLBACK(tio_tl_leave), tl);
    gtk_widget_add_controller(area, motion);

    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
    g_signal_connect(click, "pressed", G_CALLBACK(tio_tl_pressed), tl);
    g_signal_connect(click, "released", G_CALLBACK(tio_tl_released), tl);
    gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(click));

    g_signal_connect_object(window, "notify::is-active", G_CALLBACK(tio_tl_active_changed), area, 0);
    g_object_bind_property(window, "fullscreened", area, "visible",
                           G_BINDING_SYNC_CREATE | G_BINDING_INVERT_BOOLEAN);
    return area;
}

/* Attach unified frameless chrome across macOS, Linux, and Windows:
 * wraps the notebook in a GtkWindowHandle so empty tab-strip space drags the
 * window, hides the OS titlebar row, and places traffic lights at top-left. */
static inline void tio_ui_attach_unified_chrome(GtkWindow *window, GtkWidget *root,
                                                GtkWidget *notebook, GtkWidget *actions)
{
    gtk_widget_add_css_class(GTK_WIDGET(window), "tio-workspace");
    gtk_widget_add_css_class(GTK_WIDGET(window), "tio-unified");
    gtk_widget_add_css_class(root, "workspace-content");
    gtk_widget_set_overflow(root, GTK_OVERFLOW_HIDDEN);

    GtkWidget *handle = gtk_window_handle_new();
    gtk_window_handle_set_child(GTK_WINDOW_HANDLE(handle), notebook);
    gtk_widget_set_vexpand(handle, TRUE);
    gtk_box_append(GTK_BOX(root), handle);

#ifdef __APPLE__
    if (tio_macos_unified_titlebar(window)) {
        GtkWidget *lights = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_size_request(lights, 72, -1);
        gtk_box_prepend(GTK_BOX(actions), lights);
        g_object_bind_property(window, "fullscreened", lights, "visible",
                               G_BINDING_SYNC_CREATE | G_BINDING_INVERT_BOOLEAN);
        gtk_widget_add_css_class(GTK_WIDGET(window), "macos-unified");
    }
#else
    GtkWidget *hidden_titlebar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(hidden_titlebar, "tio-hidden-titlebar");
    gtk_window_set_titlebar(window, hidden_titlebar);
    GtkWidget *lights = tio_ui_traffic_lights_new(window);
    gtk_box_prepend(GTK_BOX(actions), lights);
#endif
}
