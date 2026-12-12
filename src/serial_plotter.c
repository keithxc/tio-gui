/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_plotter_private.h"
#include "ui_adaptive_controls.h"
#include "ui_adaptive_bar.h"

#define SESSION_KEY "tio-serial-plotter-session"
#define VIEW_KEY "tio-serial-plotter-view"
typedef struct {
    grefcount refs;
    TioPlotterModel *model;
    GWeakRef window;
} PlotterSession;

static void session_unref(PlotterSession *s)
{
    if (!g_ref_count_dec(&s->refs)) return;
    g_weak_ref_clear(&s->window);
    tio_plotter_model_free(s->model);
    g_free(s);
}

static void host_released(gpointer data)
{
    PlotterSession *s = data;
    g_autoptr(GtkWindow) window = g_weak_ref_get(&s->window);
    if (window) gtk_window_destroy(window);
    session_unref(s);
}

static void view_released(gpointer data)
{
    TioPlotterView *v = data;
    session_unref(v->owner);
    g_free(v);
}

static PlotterSession *session_get(GtkWidget *host)
{
    PlotterSession *s = g_object_get_data(G_OBJECT(host), SESSION_KEY);
    if (!s) {
        s = g_new0(PlotterSession, 1);
        g_ref_count_init(&s->refs);
        s->model = tio_plotter_model_new(TIO_PLOTTER_MAX_POINTS);
        g_weak_ref_init(&s->window, NULL);
        g_object_set_data_full(G_OBJECT(host), SESSION_KEY, s, host_released);
    }
    return s;
}

void tio_plotter_feed(GtkWidget *host, const guint8 *data, gsize len)
{
    g_return_if_fail(GTK_IS_WIDGET(host) && (data != NULL || !len));
    PlotterSession *s = g_object_get_data(G_OBJECT(host), SESSION_KEY);
    if (!s || !len) return;
    g_autoptr(GtkWindow) window = g_weak_ref_get(&s->window);
    if (!window || !gtk_widget_get_visible(GTK_WIDGET(window)) || !gtk_window_get_child(window)) return;
    TioPlotterView *v = g_object_get_data(G_OBJECT(window), VIEW_KEY);
    tio_plotter_model_feed(s->model, data, len, g_get_monotonic_time());
    v->dirty = TRUE;
}

static void refresh(TioPlotterView *v)
{
    TioPlotterStats stats = tio_plotter_model_stats(v->model);
    for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c) {
        const char *name = tio_plotter_model_name(v->model, c);
        char fallback[32];
        g_snprintf(fallback, sizeof fallback, _("Channel %u"), c + 1);
        const char *caption = *name ? name : fallback;
        if (g_strcmp0(gtk_check_button_get_label(v->channel[c]), caption))
            gtk_check_button_set_label(v->channel[c], caption);
        GtkWidget *label = gtk_check_button_get_child(v->channel[c]);
        if (GTK_IS_LABEL(label)) tio_adaptive_label_configure(GTK_LABEL(label));
        gtk_widget_set_tooltip_text(GTK_WIDGET(v->channel[c]), caption);
        gtk_widget_set_visible(gtk_widget_get_parent(GTK_WIDGET(v->channel[c])), !stats.channels || c < stats.channels);
    }
    g_autofree char *text = g_strdup_printf(_("%s · %u retained · %" G_GUINT64_FORMAT " accepted · %" G_GUINT64_FORMAT " rejected"),
        stats.frozen ? _("Frozen (serial RX continues)") : _("Live"), stats.count, stats.accepted, stats.rejected);
    gtk_label_set_text(v->status, text);
    tio_plotter_readout(v);
    gtk_widget_queue_draw(v->plot);
    v->dirty = FALSE;
}

static gboolean tick(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    (void)widget;
    TioPlotterView *v = data;
    gint64 now = gdk_frame_clock_get_frame_time(clock);
    if (v->dirty && now - v->last_refresh >= 33000) {
        refresh(v);
        v->last_refresh = now;
    }
    return G_SOURCE_CONTINUE;
}

static void changed(GtkWidget *widget, gpointer data)
{
    (void)widget;
    TioPlotterView *v = data;
    v->mask = 0;
    for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c)
        if (gtk_check_button_get_active(v->channel[c])) v->mask |= 1u << c;
    v->limit = (guint)gtk_spin_button_get_value_as_int(v->span);
    v->auto_y = gtk_check_button_get_active(v->automatic);
    v->low = gtk_spin_button_get_value(v->minimum);
    v->high = gtk_spin_button_get_value(v->maximum);
    gtk_widget_set_sensitive(GTK_WIDGET(v->minimum), !v->auto_y);
    gtk_widget_set_sensitive(GTK_WIDGET(v->maximum), !v->auto_y);
    gboolean valid = v->auto_y || v->low < v->high;
    if (valid) gtk_widget_remove_css_class(GTK_WIDGET(v->maximum), "error");
    else gtk_widget_add_css_class(GTK_WIDGET(v->maximum), "error");
    tio_plotter_model_freeze(v->model, gtk_check_button_get_active(v->freeze));
    v->dirty = TRUE;
    refresh(v);
}

static void cleared(GtkButton *button, gpointer data)
{
    (void)button;
    TioPlotterView *v = data;
    tio_plotter_model_clear(v->model);
    refresh(v);
}

static void csv_clicked(GtkButton *b, gpointer data) { (void)b; tio_plotter_export(data, FALSE); }
static void png_clicked(GtkButton *b, gpointer data) { (void)b; tio_plotter_export(data, TRUE); }

static void motion(GtkEventControllerMotion *controller, double x, double y, gpointer data)
{
    (void)controller;
    TioPlotterView *v = data;
    v->pointer_x = x; v->pointer_y = y; v->pointer = TRUE;
    tio_plotter_readout(v);
    gtk_widget_queue_draw(v->plot);
}

static void leave(GtkEventControllerMotion *controller, gpointer data)
{
    (void)controller;
    TioPlotterView *v = data;
    v->pointer = FALSE;
    tio_plotter_readout(v);
    gtk_widget_queue_draw(v->plot);
}

static gboolean closing(GtkWindow *window, gpointer data)
{
    (void)window;
    TioPlotterView *v = data;
    tio_plotter_model_discard_pending(v->model);
    return FALSE;
}

static GtkWidget *captioned(const char *caption, GtkWidget *control)
{
    GtkWidget *group = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    GtkWidget *label = gtk_label_new(caption);
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), control);
    gtk_box_append(GTK_BOX(group), label);
    gtk_box_append(GTK_BOX(group), control);
    gtk_widget_set_tooltip_text(control, caption);
    gtk_accessible_update_property(GTK_ACCESSIBLE(control), GTK_ACCESSIBLE_PROPERTY_LABEL, caption, -1);
    return group;
}

static GtkWidget *button(const char *caption, GCallback callback, TioPlotterView *v)
{
    GtkWidget *b = gtk_button_new_with_label(caption);
    g_signal_connect(b, "clicked", callback, v);
    return b;
}

GtkWindow *tio_plotter_open(GtkWidget *host, GtkWindow *parent)
{
    g_return_val_if_fail(GTK_IS_WIDGET(host), NULL);
    g_return_val_if_fail(!parent || GTK_IS_WINDOW(parent), NULL);
    PlotterSession *s = session_get(host);
    g_autoptr(GtkWindow) existing = g_weak_ref_get(&s->window);
    if (existing && gtk_window_get_child(existing)) {
        if (!gtk_widget_get_visible(GTK_WIDGET(existing))) tio_plotter_model_discard_pending(s->model);
        gtk_window_present(existing);
        return existing;
    }
    tio_plotter_model_discard_pending(s->model);
    tio_plotter_model_freeze(s->model, FALSE);
    TioPlotterView *v = g_new0(TioPlotterView, 1);
    v->owner = s; v->model = s->model;
    g_ref_count_inc(&s->refs);
    v->window = GTK_WINDOW(gtk_window_new());
    g_object_set_data_full(G_OBJECT(v->window), VIEW_KEY, v, view_released);
    g_weak_ref_set(&s->window, v->window);
    gtk_window_set_title(v->window, "Telemetry Plotter");
    gtk_window_set_default_size(v->window, 880, 600);
    gtk_window_set_modal(v->window, TRUE);
    gtk_window_set_transient_for(v->window, parent);
    gtk_window_set_destroy_with_parent(v->window, TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(v->window), "tio-workspace");
    GtkWidget *header = gtk_header_bar_new();
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), gtk_label_new(_("Telemetry Plotter")));
    gtk_window_set_titlebar(v->window, header);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(root, 12); gtk_widget_set_margin_end(root, 12);
    gtk_widget_set_margin_top(root, 10); gtk_widget_set_margin_bottom(root, 10);
    gtk_window_set_child(v->window, root);
    GtkWidget *help = gtk_label_new(_("One sample per line: 1,2,3 or temp:23.5 humidity:48. Up to six channels; CSV, spaces and tabs supported. Freeze pauses plot capture only."));
    tio_adaptive_label_configure(GTK_LABEL(help));
    gtk_label_set_xalign(GTK_LABEL(help), 0);
    GtkWidget *formats = gtk_expander_new(_("Input formats"));
    gtk_expander_set_child(GTK_EXPANDER(formats), help);
    gtk_box_append(GTK_BOX(root), formats);

    GtkWidget *tools = tio_adaptive_bar_new(6);
    v->freeze = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Freeze")));
    v->span = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(16, TIO_PLOTTER_MAX_POINTS, 16));
    gtk_spin_button_set_value(v->span, 256);
    tio_adaptive_bar_append(tools, GTK_WIDGET(v->freeze), 100);
    tio_adaptive_bar_append(tools, captioned(_("Visible samples"), GTK_WIDGET(v->span)), 80);
    tio_adaptive_bar_append(tools, button(_("Clear"), G_CALLBACK(cleared), v), 60);
    tio_adaptive_bar_append(tools, button(_("Export CSV…"), G_CALLBACK(csv_clicked), v), 30);
    tio_adaptive_bar_append(tools, button(_("Export PNG…"), G_CALLBACK(png_clicked), v), 20);
    gtk_box_append(GTK_BOX(root), tools);

    GtkWidget *legend = tio_adaptive_wrap_box_new(8);
    for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c) {
        GtkWidget *group = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        GtkWidget *swatch = gtk_drawing_area_new();
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(swatch), 16);
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(swatch), 12);
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(swatch), tio_plotter_swatch, GUINT_TO_POINTER(c), NULL);
        v->channel[c] = GTK_CHECK_BUTTON(gtk_check_button_new());
        gtk_check_button_set_active(v->channel[c], TRUE);
        gtk_box_append(GTK_BOX(group), swatch);
        gtk_box_append(GTK_BOX(group), GTK_WIDGET(v->channel[c]));
        tio_adaptive_wrap_box_append(legend, group);
    }
    gtk_box_append(GTK_BOX(root), legend);
    GtkWidget *axes = tio_adaptive_bar_new(6);
    v->automatic = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Auto Y")));
    gtk_check_button_set_active(v->automatic, TRUE);
    v->minimum = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(-1e12, 1e12, .1));
    v->maximum = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(-1e12, 1e12, .1));
    gtk_spin_button_set_digits(v->minimum, 3); gtk_spin_button_set_digits(v->maximum, 3);
    gtk_spin_button_set_value(v->minimum, -1); gtk_spin_button_set_value(v->maximum, 1);
    tio_adaptive_bar_append(axes, GTK_WIDGET(v->automatic), 100);
    tio_adaptive_bar_append(axes, captioned(_("Y min"), GTK_WIDGET(v->minimum)), 60);
    tio_adaptive_bar_append(axes, captioned(_("Y max"), GTK_WIDGET(v->maximum)), 60);
    gtk_box_append(GTK_BOX(root), axes);
    v->plot = gtk_drawing_area_new();
    gtk_widget_set_hexpand(v->plot, TRUE); gtk_widget_set_vexpand(v->plot, TRUE);
    gtk_widget_set_size_request(v->plot, 120, 100);
    gtk_widget_set_focusable(v->plot, TRUE);
    gtk_widget_set_tooltip_text(v->plot, _("Inspect samples with the pointer or Left/Right, Home/End keys. Escape clears the crosshair."));
    gtk_accessible_update_property(GTK_ACCESSIBLE(v->plot), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Telemetry curves"), -1);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(v->plot), tio_plotter_draw, v, NULL);
    gtk_box_append(GTK_BOX(root), v->plot);
    v->readout = GTK_LABEL(gtk_label_new(""));
    v->status = GTK_LABEL(gtk_label_new(""));
    tio_adaptive_label_configure(v->readout); tio_adaptive_label_configure(v->status);
    gtk_label_set_selectable(v->readout, TRUE);
    gtk_label_set_xalign(v->readout, 0); gtk_label_set_xalign(v->status, 0);
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(v->readout));
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(v->status));

    for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c)
        g_signal_connect(v->channel[c], "toggled", G_CALLBACK(changed), v);
    g_signal_connect(v->automatic, "toggled", G_CALLBACK(changed), v);
    g_signal_connect(v->freeze, "toggled", G_CALLBACK(changed), v);
    g_signal_connect(v->span, "value-changed", G_CALLBACK(changed), v);
    g_signal_connect(v->minimum, "value-changed", G_CALLBACK(changed), v);
    g_signal_connect(v->maximum, "value-changed", G_CALLBACK(changed), v);
    GtkEventController *controller = gtk_event_controller_motion_new();
    g_signal_connect(controller, "motion", G_CALLBACK(motion), v);
    g_signal_connect(controller, "leave", G_CALLBACK(leave), v);
    gtk_widget_add_controller(v->plot, controller);
    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(tio_plotter_key_pressed), v);
    gtk_widget_add_controller(v->plot, keys);
    g_signal_connect(v->window, "close-request", G_CALLBACK(closing), v);
    gtk_widget_add_tick_callback(GTK_WIDGET(v->window), tick, v, NULL);
    changed(NULL, v);
    tio_adaptive_window_clamp_min(v->window);
    gtk_window_present(v->window);
    return v->window;
}
