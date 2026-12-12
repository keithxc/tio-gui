/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_plotter_private.h"
#include <math.h>

/* Fixed channel-slot palette: visibility and arrival order never recolor a
 * retained series. Numeric readouts and legend names also identify channels. */
static const double palette[TIO_PLOTTER_CHANNELS][3] = {
    {.16, .48, .84}, {.85, .40, .12}, {.07, .59, .46},
    {.65, .40, .83}, {.85, .29, .43}, {.65, .53, .07}
};
typedef struct {
    double x, y, width, height, low, high;
    guint first, count;
    int text_height;
    gboolean data, valid;
} PlotRect;

static void color(cairo_t *cr, guint channel)
{
    const double *p = palette[channel % TIO_PLOTTER_CHANNELS];
    cairo_set_source_rgb(cr, p[0], p[1], p[2]);
}

void tio_plotter_swatch(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    (void)area;
    color(cr, GPOINTER_TO_UINT(data));
    cairo_set_line_width(cr, 3);
    cairo_move_to(cr, 0, height / 2.0); cairo_line_to(cr, width, height / 2.0);
    cairo_stroke(cr);
}

static void text(GtkWidget *widget, cairo_t *cr, double x, double y, const char *s, int max_width)
{
    PangoLayout *layout = gtk_widget_create_pango_layout(widget, s);
    pango_layout_set_width(layout, MAX(1, max_width) * PANGO_SCALE);
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    cairo_move_to(cr, x, y); pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

static void theme(GtkWidget *widget, GdkRGBA *fg, GdkRGBA *bg)
{
    gtk_widget_get_color(widget, fg);
    /* GTK has no replacement for named application CSS color lookup. Keep
     * this compatibility call local; Cairo follows the same live theme. */
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GtkStyleContext *context = gtk_widget_get_style_context(widget);
    /* Use the application's real live theme tokens before GTK fallbacks. */
    if (gtk_style_context_lookup_color(context, "tio_card", bg) ||
        gtk_style_context_lookup_color(context, "view_bg_color", bg) ||
        gtk_style_context_lookup_color(context, "theme_base_color", bg)) return;
    G_GNUC_END_IGNORE_DEPRECATIONS
    gboolean dark = fg->red + fg->green + fg->blue > 1.5;
    *bg = dark ? (GdkRGBA){.12f, .13f, .14f, 1} : (GdkRGBA){.98f, .98f, .97f, 1};
}

static PlotRect geometry(TioPlotterView *v, int width, int height)
{
    TioPlotterStats stats = tio_plotter_model_stats(v->model);
    PlotRect r = {.count = MIN(stats.count, v->limit), .valid = TRUE};
    r.first = stats.count - r.count;
    r.data = tio_plotter_model_range(v->model, v->mask, v->limit, &r.low, &r.high);
    if (!v->auto_y) {
        r.low = v->low; r.high = v->high;
        r.valid = isfinite(r.low) && isfinite(r.high) && r.low < r.high;
    }
    char low[64], high[64];
    g_snprintf(low, sizeof low, "%.4g", r.low);
    g_snprintf(high, sizeof high, "%.4g", r.high);
    PangoLayout *layout = gtk_widget_create_pango_layout(v->plot, low);
    int w, h, second;
    pango_layout_get_pixel_size(layout, &w, &h);
    pango_layout_set_text(layout, high, -1);
    pango_layout_get_pixel_size(layout, &second, NULL);
    g_object_unref(layout);
    r.text_height = MAX(1, h);
    r.x = MAX(w, second) + 14; r.y = h / 2.0 + 8;
    r.width = width - r.x - 14; r.height = height - r.y - h * 2 - 14;
    return r;
}

static double point_y(const PlotRect *r, double value)
{
    /* Keep off-scale segments outside the clip; do not flatten them onto the
     * axis boundary. Scaling first prevents overflow for extreme finite input. */
    double scale = MAX(1.0, MAX(fabs(value), MAX(fabs(r->low), fabs(r->high))));
    double denominator = r->high / scale - r->low / scale;
    double f = denominator > 0 ? (value / scale - r->low / scale) / denominator :
        (value < r->low ? -10 : 11);
    return r->y + r->height * (1 - CLAMP(f, -10.0, 11.0));
}

static double point_x(const PlotRect *r, guint i)
{
    return r->x + r->width * (r->count > 1 ? (double)i / (r->count - 1) : .5);
}

static guint selected(const PlotRect *r, double x)
{
    if (r->count <= 1 || r->width <= 0) return 0;
    return (guint)llround(CLAMP((x - r->x) / r->width, 0.0, 1.0) * (r->count - 1));
}

gboolean tio_plotter_key_pressed(GtkEventControllerKey *controller, guint keyval,
                                 guint keycode, GdkModifierType state, gpointer data)
{
    (void)controller; (void)keycode; (void)state;
    TioPlotterView *v = data;
    PlotRect r = geometry(v, gtk_widget_get_width(v->plot), gtk_widget_get_height(v->plot));
    guint i = v->pointer ? selected(&r, v->pointer_x) : (r.count ? r.count - 1 : 0);
    if (keyval == GDK_KEY_Escape) v->pointer = FALSE;
    else {
        if (!r.count || r.width <= 0) return FALSE;
        if (keyval == GDK_KEY_Left) i = i ? i - 1 : 0;
        else if (keyval == GDK_KEY_Right) i = MIN(i + 1, r.count - 1);
        else if (keyval == GDK_KEY_Home) i = 0;
        else if (keyval == GDK_KEY_End) i = r.count - 1;
        else return FALSE;
        v->pointer = TRUE; v->pointer_x = point_x(&r, i); v->pointer_y = r.y + r.height / 2;
    }
    tio_plotter_readout(v);
    gtk_widget_queue_draw(v->plot);
    return TRUE;
}

void tio_plotter_readout(TioPlotterView *v)
{
    PlotRect r = geometry(v, gtk_widget_get_width(v->plot), gtk_widget_get_height(v->plot));
    if (!r.count || !r.data) {
        gtk_label_set_text(v->readout, _("Waiting for numeric samples on visible channels."));
        return;
    }
    guint i = v->pointer ? selected(&r, v->pointer_x) : r.count - 1;
    TioPlotterSample s;
    tio_plotter_model_get(v->model, r.first + i, &s);
    GString *line = g_string_new(NULL);
    g_string_append_printf(line, _("Sample %" G_GUINT64_FORMAT " · %.3f s"), s.sequence, s.seconds);
    for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c) {
        if (!(v->mask & (1u << c)) || !*tio_plotter_model_name(v->model, c)) continue;
        g_string_append_printf(line, "  |  %s: ", tio_plotter_model_name(v->model, c));
        if (s.mask & (1u << c)) g_string_append_printf(line, "%.6g", s.value[c]);
        else g_string_append(line, "—");
    }
    gtk_label_set_text(v->readout, line->str);
    g_string_free(line, TRUE);
}

void tio_plotter_render(TioPlotterView *v, cairo_t *cr, int width, int height, gboolean pointer)
{
    GdkRGBA fg, bg;
    theme(v->plot, &fg, &bg);
    gdk_cairo_set_source_rgba(cr, &bg); cairo_paint(cr);
    PlotRect r = geometry(v, width, height);
    gdk_cairo_set_source_rgba(cr, &fg);
    if (!r.valid || r.width < 35 || r.height < r.text_height) {
        text(v->plot, cr, 8, 8, !r.valid ? _("Y min must be less than Y max.") : _("Enlarge the window to view the plot."), width - 16);
        return;
    }
    char label[64];
    TioPlotterSample first = {0}, last = {0};
    if (r.count) {
        tio_plotter_model_get(v->model, r.first, &first);
        tio_plotter_model_get(v->model, r.first + r.count - 1, &last);
    }
    guint divisions = (guint)CLAMP((int)(r.height / (r.text_height * 2.5)), 1, 4);
    for (guint i = 0; i <= divisions; ++i) {
        double fraction = (double)i / divisions;
        double y = r.y + r.height * fraction;
        double value = r.high * (1 - fraction) + r.low * fraction;
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, .14);
        cairo_set_line_width(cr, 1);
        cairo_move_to(cr, r.x, y); cairo_line_to(cr, r.x + r.width, y); cairo_stroke(cr);
        gdk_cairo_set_source_rgba(cr, &fg);
        g_snprintf(label, sizeof label, "%.4g", value);
        text(v->plot, cr, 4, y - r.text_height / 2.0, label, MAX(1, (int)r.x - 8));
    }
    if (r.count) {
        g_snprintf(label, sizeof label, "%" G_GUINT64_FORMAT, first.sequence);
        text(v->plot, cr, r.x, r.y + r.height + 3, label, (int)r.width);
        g_snprintf(label, sizeof label, "%" G_GUINT64_FORMAT, last.sequence);
        PangoLayout *layout = gtk_widget_create_pango_layout(v->plot, label);
        int w; pango_layout_get_pixel_size(layout, &w, NULL); g_object_unref(layout);
        if (r.width > w * 3) text(v->plot, cr, r.x + r.width - w, r.y + r.height + 3, label, w + 1);
    }
    text(v->plot, cr, r.x, height - r.text_height - 2, _("Sample"), (int)r.width);
    if (!r.data) {
        text(v->plot, cr, r.x + 8, r.y + 8, _("Waiting for numeric samples on visible channels."), (int)r.width - 16);
        return;
    }
    cairo_save(cr);
    cairo_rectangle(cr, r.x, r.y, r.width, r.height); cairo_clip(cr);
    for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c) {
        if (!(v->mask & (1u << c))) continue;
        color(cr, c); cairo_set_line_width(cr, 1.8);
        gboolean pen = FALSE;
        for (guint i = 0; i < r.count; ++i) {
            TioPlotterSample s;
            tio_plotter_model_get(v->model, r.first + i, &s);
            if (!(s.mask & (1u << c))) { pen = FALSE; continue; }
            double x = point_x(&r, i), y = point_y(&r, s.value[c]);
            if (pen) cairo_line_to(cr, x, y);
            else cairo_move_to(cr, x, y);
            pen = TRUE;
        }
        cairo_stroke(cr);
        /* Isolated and single samples must remain visible, including gaps. */
        for (guint i = 0; i < r.count; ++i) {
            TioPlotterSample s;
            tio_plotter_model_get(v->model, r.first + i, &s);
            if (!(s.mask & (1u << c))) continue;
            cairo_new_sub_path(cr);
            cairo_arc(cr, point_x(&r, i), point_y(&r, s.value[c]), 1.7, 0, 2 * G_PI);
            cairo_fill(cr);
        }
    }
    if (pointer && v->pointer && v->pointer_x >= r.x && v->pointer_x <= r.x + r.width &&
        v->pointer_y >= r.y && v->pointer_y <= r.y + r.height) {
        double x = point_x(&r, selected(&r, v->pointer_x));
        cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, .7);
        double dash[] = {3, 3}; cairo_set_dash(cr, dash, 2, 0);
        cairo_set_line_width(cr, 1);
        cairo_move_to(cr, x, r.y); cairo_line_to(cr, x, r.y + r.height);
        cairo_move_to(cr, r.x, v->pointer_y); cairo_line_to(cr, r.x + r.width, v->pointer_y);
        cairo_stroke(cr); cairo_set_dash(cr, NULL, 0, 0);
        TioPlotterSample s;
        tio_plotter_model_get(v->model, r.first + selected(&r, v->pointer_x), &s);
        for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c) {
            if (!(s.mask & v->mask & (1u << c))) continue;
            color(cr, c); cairo_arc(cr, x, point_y(&r, s.value[c]), 4, 0, 2 * G_PI); cairo_fill(cr);
        }
    }
    cairo_restore(cr);
}

void tio_plotter_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    (void)area;
    tio_plotter_render(data, cr, width, height, TRUE);
}

static cairo_status_t png_write(void *data, const unsigned char *bytes, unsigned int length)
{
    g_byte_array_append(data, bytes, length);
    return CAIRO_STATUS_SUCCESS;
}

GBytes *tio_plotter_png(TioPlotterView *v, GError **error)
{
    int width = CLAMP(gtk_widget_get_width(v->plot), 640, 1600);
    int height = CLAMP(gtk_widget_get_height(v->plot), 320, 1000);
    GString *heading = g_string_new(_("Telemetry Plotter"));
    g_string_append_c(heading, '\n');
    for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c) {
        if (!(v->mask & (1u << c)) || !*tio_plotter_model_name(v->model, c)) continue;
        g_string_append_printf(heading, "  %u: %s", c + 1, tio_plotter_model_name(v->model, c));
    }
    PangoLayout *layout = gtk_widget_create_pango_layout(v->plot, heading->str);
    pango_layout_set_width(layout, (width - 24) * PANGO_SCALE);
    pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
    int heading_height;
    pango_layout_get_pixel_size(layout, NULL, &heading_height);
    heading_height += 20;
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height + heading_height);
    cairo_t *cr = cairo_create(surface);
    GdkRGBA fg, bg; theme(v->plot, &fg, &bg);
    gdk_cairo_set_source_rgba(cr, &bg); cairo_paint(cr);
    gdk_cairo_set_source_rgba(cr, &fg);
    cairo_move_to(cr, 12, 8); pango_cairo_show_layout(cr, layout);
    g_object_unref(layout); g_string_free(heading, TRUE);
    /* A colored key accompanies names in the standalone exported artifact. */
    for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c) {
        color(cr, c); cairo_rectangle(cr, 12 + c * 20, heading_height - 7, 15, 3); cairo_fill(cr);
    }
    cairo_save(cr);
    cairo_rectangle(cr, 0, heading_height, width, height); cairo_clip(cr);
    cairo_translate(cr, 0, heading_height);
    tio_plotter_render(v, cr, width, height, FALSE);
    cairo_restore(cr);
    cairo_status_t status = cairo_status(cr);
    cairo_destroy(cr);
    if (status == CAIRO_STATUS_SUCCESS) status = cairo_surface_status(surface);
    GByteArray *bytes = g_byte_array_new();
    if (status == CAIRO_STATUS_SUCCESS) status = cairo_surface_write_to_png_stream(surface, png_write, bytes);
    cairo_surface_destroy(surface);
    if (status != CAIRO_STATUS_SUCCESS) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", cairo_status_to_string(status));
        g_byte_array_unref(bytes);
        return NULL;
    }
    return g_byte_array_free_to_bytes(bytes);
}
