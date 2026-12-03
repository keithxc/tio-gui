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

typedef struct {
    GtkWindow *window;
    GtkWidget *header;
    GtkGesture *drag;
    GtkGesture *click;
    gboolean dragging_allowed;
} TioHeaderDrag;

static inline GtkWidget *tio_chrome_find_header(GtkWidget *notebook)
{
    for (GtkWidget *child = gtk_widget_get_first_child(notebook);
         child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        if (g_strcmp0(gtk_widget_get_css_name(child), "header") == 0)
            return child;
    }
    return NULL;
}

static inline gboolean tio_chrome_header_is_empty(GtkWidget *header, double x, double y)
{
    GtkWidget *picked = gtk_widget_pick(header, x, y, GTK_PICK_DEFAULT);
    if (!picked) return FALSE;
    for (GtkWidget *w = picked; w && w != header; w = gtk_widget_get_parent(w)) {
        const char *css = gtk_widget_get_css_name(w);
        if (g_strcmp0(css, "tabs") == 0) continue;
        if (GTK_IS_BOX(w) && g_strcmp0(css, "box") == 0) continue;
        return FALSE;
    }
    return TRUE;
}

static inline void tio_hd_titlebar_action(TioHeaderDrag *hd, GtkGestureClick *gesture,
                                          GdkTitlebarGesture kind, const char *setting_prop,
                                          const char *fallback_action)
{
    GtkNative *native = gtk_widget_get_native(hd->header);
    GdkSurface *surface = native ? gtk_native_get_surface(native) : NULL;
    if (!GDK_IS_TOPLEVEL(surface)) return;
    if (gdk_toplevel_titlebar_gesture(GDK_TOPLEVEL(surface), kind)) return;

    g_autofree gchar *action = NULL;
    GtkSettings *settings = gtk_widget_get_settings(hd->header);
    if (settings && setting_prop)
        g_object_get(settings, setting_prop, &action, NULL);
    const char *act = (action && *action) ? action : fallback_action;
    if (!act || g_str_equal(act, "none")) return;

    if (g_str_has_prefix(act, "toggle-maximize")) {
        if (hd->window && gtk_window_get_resizable(hd->window)) {
            if (gtk_window_is_maximized(hd->window)) gtk_window_unmaximize(hd->window);
            else gtk_window_maximize(hd->window);
        }
    } else if (g_str_equal(act, "minimize")) {
        if (hd->window) gtk_window_minimize(hd->window);
    } else if (g_str_equal(act, "lower")) {
        gdk_toplevel_lower(GDK_TOPLEVEL(surface));
    } else if (g_str_equal(act, "menu")) {
        GdkEvent *event = gtk_event_controller_get_current_event(GTK_EVENT_CONTROLLER(gesture));
        if (event) gdk_toplevel_show_window_menu(GDK_TOPLEVEL(surface), event);
    }
}

static inline void tio_hd_drag_begin(GtkGestureDrag *gesture, double start_x, double start_y, gpointer data)
{
    TioHeaderDrag *hd = data;
    GdkDevice *device = gtk_gesture_get_device(GTK_GESTURE(gesture));
    hd->dragging_allowed =
        (!device || !gdk_display_device_is_grabbed(gtk_widget_get_display(hd->header), device)) &&
        tio_chrome_header_is_empty(hd->header, start_x, start_y);
    if (!hd->dragging_allowed)
        gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_DENIED);
}

static inline void tio_hd_drag_update(GtkGestureDrag *gesture, double offset_x, double offset_y, gpointer data)
{
    TioHeaderDrag *hd = data;
    if (!hd->dragging_allowed) return;
    if (!gtk_drag_check_threshold(hd->header, 0, 0, (int)round(offset_x), (int)round(offset_y)))
        return;

    double start_x = 0.0, start_y = 0.0;
    if (!gtk_gesture_drag_get_start_point(gesture, &start_x, &start_y)) return;

    GtkNative *native = gtk_widget_get_native(hd->header);
    GdkSurface *surface = native ? gtk_native_get_surface(native) : NULL;
    if (!GDK_IS_TOPLEVEL(surface)) return;

    graphene_point_t src = GRAPHENE_POINT_INIT((float)start_x, (float)start_y);
    graphene_point_t dst;
    if (!gtk_widget_compute_point(hd->header, GTK_WIDGET(native), &src, &dst)) return;

    double nx = 0.0, ny = 0.0;
    gtk_native_get_surface_transform(native, &nx, &ny);

    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    if (GTK_IS_WINDOW(native) && gtk_window_is_fullscreen(GTK_WINDOW(native)))
        gtk_window_unfullscreen(GTK_WINDOW(native));

    gdk_toplevel_begin_move(
        GDK_TOPLEVEL(surface),
        gtk_gesture_get_device(GTK_GESTURE(gesture)),
        (int)gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)),
        (double)dst.x + nx,
        (double)dst.y + ny,
        gtk_event_controller_get_current_event_time(GTK_EVENT_CONTROLLER(gesture)));

    hd->dragging_allowed = FALSE;
    gtk_event_controller_reset(GTK_EVENT_CONTROLLER(hd->drag));
    gtk_event_controller_reset(GTK_EVENT_CONTROLLER(hd->click));
}

static inline void tio_hd_drag_end(GtkGestureDrag *gesture, double offset_x, double offset_y, gpointer data)
{
    (void)gesture; (void)offset_x; (void)offset_y;
    ((TioHeaderDrag *)data)->dragging_allowed = FALSE;
}

static inline void tio_hd_click_pressed(GtkGestureClick *gesture, int n_press, double x, double y, gpointer data)
{
    TioHeaderDrag *hd = data;
    GdkDevice *device = gtk_gesture_get_device(GTK_GESTURE(gesture));
    if ((device && gdk_display_device_is_grabbed(gtk_widget_get_display(hd->header), device)) ||
        !tio_chrome_header_is_empty(hd->header, x, y)) {
        gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_DENIED);
        return;
    }

    guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));
    if (button == GDK_BUTTON_PRIMARY && n_press == 2) {
        gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
        tio_hd_titlebar_action(hd, gesture, GDK_TITLEBAR_GESTURE_DOUBLE_CLICK,
                               "gtk-titlebar-double-click", "toggle-maximize");
        hd->dragging_allowed = FALSE;
        gtk_event_controller_reset(GTK_EVENT_CONTROLLER(hd->drag));
        gtk_event_controller_reset(GTK_EVENT_CONTROLLER(hd->click));
    } else if (button == GDK_BUTTON_SECONDARY && n_press == 1) {
        gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
        tio_hd_titlebar_action(hd, gesture, GDK_TITLEBAR_GESTURE_RIGHT_CLICK,
                               "gtk-titlebar-right-click", "menu");
        gtk_event_controller_reset(GTK_EVENT_CONTROLLER(hd->click));
    } else if (button == GDK_BUTTON_MIDDLE && n_press == 1) {
        gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
        tio_hd_titlebar_action(hd, gesture, GDK_TITLEBAR_GESTURE_MIDDLE_CLICK,
                               "gtk-titlebar-middle-click", "none");
        gtk_event_controller_reset(GTK_EVENT_CONTROLLER(hd->click));
    }
}

static inline void tio_ui_attach_header_drag(GtkWindow *window, GtkWidget *notebook)
{
    GtkWidget *header = tio_chrome_find_header(notebook);
    if (!header) return;

    TioHeaderDrag *hd = g_new0(TioHeaderDrag, 1);
    hd->window = window;
    hd->header = header;

    hd->drag = gtk_gesture_drag_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(hd->drag), GDK_BUTTON_PRIMARY);
    g_signal_connect(hd->drag, "drag-begin", G_CALLBACK(tio_hd_drag_begin), hd);
    g_signal_connect(hd->drag, "drag-update", G_CALLBACK(tio_hd_drag_update), hd);
    g_signal_connect(hd->drag, "drag-end", G_CALLBACK(tio_hd_drag_end), hd);
    gtk_widget_add_controller(header, GTK_EVENT_CONTROLLER(hd->drag));

    hd->click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(hd->click), 0);
    g_signal_connect(hd->click, "pressed", G_CALLBACK(tio_hd_click_pressed), hd);
    gtk_widget_add_controller(header, GTK_EVENT_CONTROLLER(hd->click));

    g_object_set_data_full(G_OBJECT(header), "tio-header-drag", hd, g_free);
}

/* Attach unified frameless chrome across macOS, Linux, and Windows:
 * binds window dragging and titlebar clicks strictly to empty space in the
 * notebook's top header strip (never wrapping the page content stack), hides
 * the OS titlebar row, and places traffic lights at top-left. */
static inline void tio_ui_attach_unified_chrome(GtkWindow *window, GtkWidget *root,
                                                GtkWidget *notebook, GtkWidget *actions)
{
    gtk_widget_add_css_class(GTK_WIDGET(window), "tio-workspace");
    gtk_widget_add_css_class(GTK_WIDGET(window), "tio-unified");
    gtk_widget_add_css_class(root, "workspace-content");
    gtk_widget_set_overflow(root, GTK_OVERFLOW_HIDDEN);

    gtk_widget_set_vexpand(notebook, TRUE);
    gtk_box_append(GTK_BOX(root), notebook);
    tio_ui_attach_header_drag(window, notebook);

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
