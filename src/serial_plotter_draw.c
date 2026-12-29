/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_plotter_private.h"
#include <math.h>

/* Fixed channel-slot palette: visibility and arrival order never recolor a
 * retained series. Numeric readouts and legend names also identify channels. */
static const guint32 palette[TIO_PLOTTER_CHANNELS] = {
    0xF06936, /* warm orange */
    0xD69D37, /* amber */
    0x79917A, /* sage green */
    0x70899B, /* slate blue */
    0xAB8848, /* ochre */
    0xD77B68  /* coral */
};
typedef struct {
    double x, y, width, height, low, high;
    guint first, count;
    int text_height;
    gboolean data, valid;
} PlotRect;

static void color(cairo_t *cr, guint channel)
{
    guint32 p = palette[channel % TIO_PLOTTER_CHANNELS];
    cairo_set_source_rgb(cr, ((p >> 16) & 255) / 255.0,
                        ((p >> 8) & 255) / 255.0, (p & 255) / 255.0);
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
    gtk_style_context_lookup_color(context, "tio_ink", fg);
    /* Use the application's real live theme tokens before GTK fallbacks. */
    if (gtk_style_context_lookup_color(context, "tio_card", bg) ||
        gtk_style_context_lookup_color(context, "view_bg_color", bg) ||
        gtk_style_context_lookup_color(context, "theme_base_color", bg)) return;
    G_GNUC_END_IGNORE_DEPRECATIONS
    gboolean dark = fg->red + fg->green + fg->blue > 1.5;
    *bg = dark ? (GdkRGBA){.12f, .13f, .14f, 1} : (GdkRGBA){.98f, .98f, .97f, 1};
}

static guint grid_rows(const PlotRect *r)
{
    /* Even divisions keep the central scope axis on a labeled grid line. */
    return (guint)CLAMP((int)(r->height / (r->text_height * 2.5)) / 2 * 2, 2, 8);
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
    PangoLayout *layout = gtk_widget_create_pango_layout(v->plot, "0");
    int w = 0, h;
    pango_layout_get_pixel_size(layout, NULL, &h);
    r.text_height = MAX(1, h);
    r.y = h / 2.0 + 12; r.height = height - r.y - h * 2 - 22;
    guint divisions = grid_rows(&r);
    for (guint i = 0; i <= divisions; ++i) {
        double fraction = (double)i / divisions;
        char label[64];
        g_snprintf(label, sizeof label, "%.4g", r.high * (1 - fraction) + r.low * fraction);
        pango_layout_set_text(layout, label, -1);
        int measured; pango_layout_get_pixel_size(layout, &measured, NULL);
        w = MAX(w, measured);
    }
    g_object_unref(layout);
    r.x = w + 20; r.width = width - r.x - 18;
    return r;
}

double tio_plotter_point_y(double value, double low, double high, double y, double height)
{
    /* Keep off-scale segments outside the clip; do not flatten them onto the
     * axis boundary. Scaling first prevents overflow for extreme finite input. */
    if (value >= low && value <= high)
        return y + height * (1 - tio_plotter_fraction(value, low, high));
    double scale = MAX(fabs(value), MAX(fabs(low), fabs(high)));
    double denominator = high / scale - low / scale;
    double f = denominator > 0 ? (value / scale - low / scale) / denominator :
        (value < low ? -10 : 11);
    return y + height * (1 - CLAMP(f, -10.0, 11.0));
}

static double point_y(const PlotRect *r, double value)
{
    return tio_plotter_point_y(value, r->low, r->high, r->y, r->height);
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

static void rounded(cairo_t *cr, double x, double y, double w, double h, double radius)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - radius, y + radius, radius, -G_PI / 2, 0);
    cairo_arc(cr, x + w - radius, y + h - radius, radius, 0, G_PI / 2);
    cairo_arc(cr, x + radius, y + h - radius, radius, G_PI / 2, G_PI);
    cairo_arc(cr, x + radius, y + radius, radius, G_PI, G_PI * 1.5);
    cairo_close_path(cr);
}

static void surface(cairo_t *cr, const PlotRect *r, gboolean dark)
{
    /* A recessed ceramic/anodized well, with a shadow at its upper lip and a
     * thin reflected highlight below. GTK retains its normal control metrics. */
    double x = r->x - 6, y = r->y - 6, w = r->width + 12, h = r->height + 12;
    rounded(cr, x, y + 1, w, h, 5);
    cairo_set_source_rgba(cr, 1, .97, .90, dark ? .12 : .85); cairo_fill(cr);
    rounded(cr, x, y - 1, w, h, 5);
    cairo_set_source_rgba(cr, .08, .07, .05, dark ? .85 : .35); cairo_fill(cr);
    rounded(cr, x + 1, y + 1, w - 2, h - 2, 4);
    cairo_pattern_t *well = cairo_pattern_create_linear(0, y, 0, y + h);
    if (dark) {
        cairo_pattern_add_color_stop_rgb(well, 0, .10, .11, .095);
        cairo_pattern_add_color_stop_rgb(well, 1, .14, .15, .13);
    } else {
        cairo_pattern_add_color_stop_rgb(well, 0, .94, .92, .87);
        cairo_pattern_add_color_stop_rgb(well, 1, .985, .976, .95);
    }
    cairo_set_source(cr, well); cairo_fill(cr); cairo_pattern_destroy(well);
    cairo_set_source_rgba(cr, 0, 0, 0, dark ? .45 : .12);
    cairo_set_line_width(cr, 2);
    cairo_move_to(cr, x + 4, y + 2); cairo_line_to(cr, x + w - 4, y + 2); cairo_stroke(cr);
}

static void graticule(cairo_t *cr, const PlotRect *r, const GdkRGBA *fg)
{
    guint columns = (guint)CLAMP((int)(r->width / 70), 2, 10);
    guint rows = grid_rows(r);
    cairo_set_line_width(cr, 1);
    for (guint minor = 0; minor < 2; ++minor) {
        guint subdivisions = minor ? 5 : 1;
        cairo_set_source_rgba(cr, fg->red, fg->green, fg->blue, minor ? .045 : .14);
        for (guint i = 0; i <= columns * subdivisions; ++i) {
            if (minor && i % subdivisions == 0) continue;
            double x = r->x + r->width * i / (columns * subdivisions);
            cairo_move_to(cr, x, r->y); cairo_line_to(cr, x, r->y + r->height);
        }
        for (guint i = 0; i <= rows * subdivisions; ++i) {
            if (minor && i % subdivisions == 0) continue;
            double y = r->y + r->height * i / (rows * subdivisions);
            cairo_move_to(cr, r->x, y); cairo_line_to(cr, r->x + r->width, y);
        }
        cairo_stroke(cr);
    }
    /* Central scope axes and small calibration ticks. */
    double cx = r->x + r->width / 2, cy = r->y + r->height / 2;
    cairo_set_source_rgba(cr, fg->red, fg->green, fg->blue, .26);
    cairo_move_to(cr, cx, r->y); cairo_line_to(cr, cx, r->y + r->height);
    cairo_move_to(cr, r->x, cy); cairo_line_to(cr, r->x + r->width, cy);
    for (guint i = 1; i < columns * 5; ++i) {
        double x = r->x + r->width * i / (columns * 5);
        cairo_move_to(cr, x, cy - 2); cairo_line_to(cr, x, cy + 2);
    }
    for (guint i = 1; i < rows * 5; ++i) {
        double y = r->y + r->height * i / (rows * 5);
        cairo_move_to(cr, cx - 2, y); cairo_line_to(cr, cx + 2, y);
    }
    cairo_stroke(cr);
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
        gtk_label_set_text(v->readout, "—");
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
        if (!r.valid) text(v->plot, cr, 8, 8, _("Y min must be less than Y max."), width - 16);
        return;
    }
    surface(cr, &r, bg.red + bg.green + bg.blue < 1.5);
    graticule(cr, &r, &fg);
    char label[64];
    TioPlotterSample first = {0}, last = {0};
    if (r.count) {
        tio_plotter_model_get(v->model, r.first, &first);
        tio_plotter_model_get(v->model, r.first + r.count - 1, &last);
    }
    guint divisions = grid_rows(&r);
    for (guint i = 0; i <= divisions; ++i) {
        double fraction = (double)i / divisions;
        double y = r.y + r.height * fraction;
        double value = r.high * (1 - fraction) + r.low * fraction;
        gdk_cairo_set_source_rgba(cr, &fg);
        g_snprintf(label, sizeof label, "%.4g", value);
        text(v->plot, cr, 4, y - r.text_height / 2.0, label, MAX(1, (int)r.x - 8));
    }
    if (r.count) {
        g_snprintf(label, sizeof label, "%" G_GUINT64_FORMAT, first.sequence);
        PangoLayout *layout = gtk_widget_create_pango_layout(v->plot, label);
        int first_width; pango_layout_get_pixel_size(layout, &first_width, NULL);
        g_object_unref(layout);
        double x = r.count == 1 ? r.x + (r.width - first_width) / 2 : r.x;
        if (first_width <= r.width)
            text(v->plot, cr, x, r.y + r.height + 3, label, first_width + 1);
        g_snprintf(label, sizeof label, "%" G_GUINT64_FORMAT, last.sequence);
        layout = gtk_widget_create_pango_layout(v->plot, label);
        int w; pango_layout_get_pixel_size(layout, &w, NULL); g_object_unref(layout);
        if (r.count > 1 && r.width > first_width + w + 12)
            text(v->plot, cr, r.x + r.width - w, r.y + r.height + 3, label, w + 1);
    }
    {
        const char *axis_title = _("Sample index");
        PangoLayout *layout = gtk_widget_create_pango_layout(v->plot, axis_title);
        int tw = 0; pango_layout_get_pixel_size(layout, &tw, NULL); g_object_unref(layout);
        double tx = r.x + MAX(0.0, (r.width - tw) / 2.0);
        text(v->plot, cr, tx, height - r.text_height - 4, axis_title, (int)r.width);
    }
    if (!r.data) {
        return;
    }
    cairo_save(cr);
    cairo_rectangle(cr, r.x, r.y, r.width, r.height); cairo_clip(cr);
    for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c) {
        if (!(v->mask & (1u << c))) continue;
        color(cr, c); cairo_set_line_width(cr, 2.2);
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
