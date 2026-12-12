/* SPDX-License-Identifier: GPL-3.0-only */
#include "ui_adaptive_metrics.h"
#include <stdarg.h>
#include <string.h>

#define METRICS_KEY "tio-ui-adaptive-metrics"
#define SAMPLE_KEY "tio-ui-adaptive-sample"
#define WINDOW_KEY "tio-ui-adaptive-window-class"

typedef struct {
    guint context_serial, map_serial, layout_serial, generation;
    PangoContext *context;
    PangoLayout *layout;
    TioUiAdaptiveMetrics metrics;
} MetricsSample;

typedef struct MetricsEngine MetricsEngine;
typedef struct {
    GWeakRef widget;
    GdkSurface *surface;
    GdkFrameClock *clock;
    MetricsEngine *engine;
    guint generation, font_serial;
} NativeWatch;

struct MetricsEngine {
    GdkDisplay *display;                 /* owner, not a reference cycle */
    GtkSettings *settings;
    GListModel *windows;
    GtkCssProvider *provider;
    GPtrArray *natives;
    char *css;
    guint idle, generation, scan, next_id;
    gboolean applying;
};

static void metrics_queue(MetricsEngine *engine);

static double metrics_scale(GtkWidget *widget)
{
    GtkNative *native = gtk_widget_get_native(widget);
    GdkSurface *surface = native ? gtk_native_get_surface(native) : NULL;
    if (surface) return MAX(1.0, gdk_surface_get_scale(surface));
    return MAX(1, gtk_widget_get_scale_factor(widget));
}

static void metrics_finish(TioUiAdaptiveMetrics *m)
{
    /* One optical pixel per 32 logical line pixels. Additional space only
     * comes from measured overhangs and the top-edge raster guard. */
    m->pad_v = MAX(1, m->line_h / 32);
    int inset = m->ascent_pad + m->descent_pad + m->cap_guard + 2 * m->pad_v + 2;
    m->ctrl_min_h = m->line_h + inset;
    m->tab_min_h = m->line_h + inset;
    m->chip_min_h = m->line_h + inset;
    m->row_gap = CLAMP(m->line_h / 6, 2, 4);
    m->card_pad = CLAMP(m->line_h / 3, 4, 8);
}

static void metrics_extents(TioUiAdaptiveMetrics *m, PangoLayout *layout)
{
    /* Per-line extents keep wrapped captions from inflating every control.
     * Ink can overhang the logical line, especially in fallback CJK fonts. */
    PangoLayoutIter *iter = pango_layout_get_iter(layout);
    do {
        PangoRectangle ink, logical;
        pango_layout_iter_get_line_extents(iter, &ink, &logical);
        m->line_h = MAX(m->line_h, PANGO_PIXELS_CEIL(logical.height));
        if (ink.height > 0) {
            m->ascent_pad = MAX(m->ascent_pad,
                PANGO_PIXELS_CEIL(MAX(0, logical.y - ink.y)));
            m->descent_pad = MAX(m->descent_pad,
                PANGO_PIXELS_CEIL(MAX(0, ink.y + ink.height - logical.y - logical.height)));
        }
    } while (pango_layout_iter_next_line(iter));
    pango_layout_iter_free(iter);
}

TioUiAdaptiveMetrics tio_ui_adaptive_metrics_measure(GtkWidget *widget)
{
    g_return_val_if_fail(GTK_IS_WIDGET(widget), ((TioUiAdaptiveMetrics){0}));
    TioUiAdaptiveMetrics m = {.scale = metrics_scale(widget), .line_h = 1};
    PangoContext *context = gtk_widget_get_pango_context(widget);
    PangoLayout *actual = GTK_IS_LABEL(widget) ? gtk_label_get_layout(GTK_LABEL(widget)) : NULL;
    const PangoFontDescription *font = actual ? pango_layout_get_font_description(actual) : NULL;
    if (!font) font = pango_context_get_font_description(context);
    PangoFontMetrics *fm = pango_context_get_metrics(context, font, pango_context_get_language(context));
    int ascent = pango_font_metrics_get_ascent(fm);
    int descent = pango_font_metrics_get_descent(fm);
    m.line_h = MAX(1, PANGO_PIXELS_CEIL(MAX(ascent + descent, pango_font_metrics_get_height(fm))));
    pango_font_metrics_unref(fm);
    PangoLayout *mixed = actual ? pango_layout_copy(actual) : gtk_widget_create_pango_layout(widget, NULL);
    pango_layout_set_text(mixed, "Ag中文gy123", -1);
    pango_layout_set_width(mixed, -1);
    pango_layout_set_height(mixed, -1);
    pango_layout_set_ellipsize(mixed, PANGO_ELLIPSIZE_NONE);
    metrics_extents(&m, mixed);
    PangoRectangle ink, logical;
    pango_layout_get_pixel_extents(mixed, &ink, &logical);
    /* Retain the mixed-script ink plus a pixel above and below. GTK uses
     * this unitless ratio to remove excess font leading without changing the
     * point size. The root window is sampled outside the compact CSS scope. */
    m.compact_line_height = CLAMP((ink.height + 2.0) / MAX(1, logical.height), 0.8, 1.0);
    if (actual) metrics_extents(&m, actual);
    g_object_unref(mixed);
#ifdef __APPLE__
    /* CoreText's 1x cap rasterization needs breathing room above the ink. */
    m.cap_guard = m.scale < 1.5 ? 1 : 0;
#else
    m.cap_guard = 0;
#endif
    metrics_finish(&m);
    return m;
}

static void metrics_sample_free(gpointer data)
{
    MetricsSample *sample = data;
    g_clear_object(&sample->context);
    g_clear_object(&sample->layout);
    g_free(sample);
}

static TioUiAdaptiveMetrics metrics_sample(GtkWidget *widget, MetricsEngine *engine)
{
    PangoContext *context = gtk_widget_get_pango_context(widget);
    PangoFontMap *map = pango_context_get_font_map(context);
    PangoLayout *layout = GTK_IS_LABEL(widget) ? gtk_label_get_layout(GTK_LABEL(widget)) : NULL;
    guint cs = pango_context_get_serial(context), ms = map ? pango_font_map_get_serial(map) : 0;
    guint ls = layout ? pango_layout_get_serial(layout) : 0;
    MetricsSample *sample = g_object_get_data(G_OBJECT(widget), SAMPLE_KEY);
    if (!sample) {
        sample = g_new0(MetricsSample, 1);
        g_object_set_data_full(G_OBJECT(widget), SAMPLE_KEY, sample, metrics_sample_free);
    }
    if (sample->context != context || sample->layout != layout || sample->context_serial != cs ||
        sample->map_serial != ms || sample->layout_serial != ls ||
        sample->generation != engine->generation || sample->metrics.scale != metrics_scale(widget)) {
        sample->metrics = tio_ui_adaptive_metrics_measure(widget);
        g_set_object(&sample->context, context);
        g_set_object(&sample->layout, layout);
        sample->context_serial = cs; sample->map_serial = ms; sample->layout_serial = ls;
        sample->generation = engine->generation;
    }
    return sample->metrics;
}

static void metrics_notify(GObject *object, GParamSpec *pspec, gpointer data)
{
    (void)object; (void)pspec;
    MetricsEngine *engine = data;
    engine->generation++;               /* settings also invalidate font-map caches */
    metrics_queue(engine);
}

static void metrics_monitor(GdkSurface *surface, GdkMonitor *monitor, gpointer data)
{
    (void)surface; (void)monitor;
    NativeWatch *watch = data;
    metrics_queue(watch->engine);
}

static void metrics_native_notify(GObject *object, GParamSpec *pspec, gpointer data)
{
    NativeWatch *watch = data;
    metrics_notify(object, pspec, watch->engine);
}

static void metrics_native_layout(GdkFrameClock *clock, gpointer data)
{
    NativeWatch *watch = data;
    (void)clock;
    GtkWidget *window = g_weak_ref_get(&watch->widget);
    if (!window) return;
    guint serial = pango_context_get_serial(gtk_widget_get_pango_context(window));
    if (watch->font_serial != serial) {
        watch->font_serial = serial;
        metrics_queue(watch->engine);
    }
    g_object_unref(window);
}

static void native_watch_free(gpointer data)
{
    NativeWatch *watch = data;
    if (watch->surface) g_signal_handlers_disconnect_by_data(watch->surface, watch);
    if (watch->clock) g_signal_handlers_disconnect_by_data(watch->clock, watch);
    g_clear_object(&watch->surface);
    g_clear_object(&watch->clock);
    g_weak_ref_clear(&watch->widget);
    g_free(watch);
}

static void metrics_watch_native(MetricsEngine *engine, GtkWidget *widget)
{
    if (!GTK_IS_NATIVE(widget) || !gtk_widget_get_realized(widget)) return;
    NativeWatch *watch = NULL;
    for (guint i = 0; i < engine->natives->len; i++) {
        NativeWatch *candidate = g_ptr_array_index(engine->natives, i);
        GObject *owner = g_weak_ref_get(&candidate->widget);
        gboolean same = owner == G_OBJECT(widget);
        g_clear_object(&owner);
        if (same) { watch = candidate; break; }
    }
    if (!watch) {
        watch = g_new0(NativeWatch, 1);
        watch->engine = engine;
        g_weak_ref_init(&watch->widget, widget);
        g_ptr_array_add(engine->natives, watch);
    }
    watch->generation = engine->scan;
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(widget));
    GdkFrameClock *clock = gtk_widget_get_frame_clock(widget);
    if (watch->surface != surface) {
        if (watch->surface) g_signal_handlers_disconnect_by_data(watch->surface, watch);
        g_set_object(&watch->surface, surface);
        if (surface) {
            g_signal_connect(surface, "notify::scale", G_CALLBACK(metrics_native_notify), watch);
            g_signal_connect(surface, "notify::scale-factor", G_CALLBACK(metrics_native_notify), watch);
            g_signal_connect(surface, "enter-monitor", G_CALLBACK(metrics_monitor), watch);
            g_signal_connect(surface, "leave-monitor", G_CALLBACK(metrics_monitor), watch);
        }
    }
    if (watch->clock != clock) {
        if (watch->clock) g_signal_handlers_disconnect_by_data(watch->clock, watch);
        g_set_object(&watch->clock, clock);
        if (clock) g_signal_connect_after(clock, "layout", G_CALLBACK(metrics_native_layout), watch);
    }
}

enum { ROLE_NONE = -1, ROLE_CTRL, ROLE_TAB, ROLE_CHIP, ROLE_COUNT };

static void metrics_merge(TioUiAdaptiveMetrics *to, TioUiAdaptiveMetrics from)
{
    to->line_h = MAX(to->line_h, from.line_h);
    to->ascent_pad = MAX(to->ascent_pad, from.ascent_pad);
    to->descent_pad = MAX(to->descent_pad, from.descent_pad);
    to->cap_guard = MAX(to->cap_guard, from.cap_guard);
}

static void metrics_walk(MetricsEngine *engine, GtkWidget *widget, int role,
                         TioUiAdaptiveMetrics metrics[ROLE_COUNT])
{

    const char *name = gtk_widget_get_css_name(widget);
    if (!strcmp(name, "tab")) role = ROLE_TAB;
    else if (gtk_widget_has_css_class(widget, "tio-chip") ||
             gtk_widget_has_css_class(widget, "session-status") ||
             gtk_widget_has_css_class(widget, "tio-macro-key") ||
             gtk_widget_has_css_class(widget, "tio-hex-latch")) role = ROLE_CHIP;
    else if (role != ROLE_TAB && (GTK_IS_BUTTON(widget) || GTK_IS_ENTRY(widget) ||
             GTK_IS_SEARCH_ENTRY(widget) || GTK_IS_SPIN_BUTTON(widget) ||
             GTK_IS_DROP_DOWN(widget) || GTK_IS_CHECK_BUTTON(widget) ||
             !strcmp(name, "modelbutton"))) role = ROLE_CTRL;
    /* Terminal contents and large headings do not set the control font size. */
    if (GTK_IS_TEXT_VIEW(widget) || !strcmp(name, "terminal")) return;
    if (role >= 0 && (GTK_IS_LABEL(widget) || !strcmp(name, "text") ||
                     GTK_IS_ENTRY(widget) || GTK_IS_SEARCH_ENTRY(widget)))
        metrics_merge(&metrics[role], metrics_sample(widget, engine));
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child))
        metrics_walk(engine, child, role, metrics);
}

static void metrics_rule(GString *css, const char *scope, const char *selectors,
                         const char *format, ...) G_GNUC_PRINTF(4, 5);

static void metrics_rule(GString *css, const char *scope, const char *selectors,
                         const char *format, ...)
{
    g_auto(GStrv) parts = g_strsplit(selectors, ",", -1);
    for (guint i = 0; parts[i]; i++)
        g_string_append_printf(css, "%s%s %s", i ? "," : "", scope, parts[i]);
    g_string_append(css, " {");
    va_list args;
    va_start(args, format);
    g_string_append_vprintf(css, format, args);
    va_end(args);
    g_string_append(css, "}\n");
}

static void metrics_window_css(GString *css, const char *scope, TioUiAdaptiveMetrics m[ROLE_COUNT])
{
    for (int i = 0; i < ROLE_COUNT; i++) metrics_finish(&m[i]);
    TioUiAdaptiveMetrics c = m[ROLE_CTRL], t = m[ROLE_TAB], h = m[ROLE_CHIP];
    int top = c.ascent_pad + c.cap_guard + c.pad_v;
    int bottom = c.descent_pad + c.pad_v;
    metrics_rule(css, scope, "button,entry,searchentry,spinbutton > text,spinbutton > button,popover modelbutton,popover .menu-item",
        "min-height:%dpx;padding-top:%dpx;padding-bottom:%dpx;",
        c.ctrl_min_h - top - bottom - 2, top, bottom);
    metrics_rule(css, scope, "spinbutton", "min-height:0;padding:0;");
    metrics_rule(css, scope, "button label,checkbutton label,dropdown label", "min-height:0;padding-top:0;padding-bottom:0;");
    metrics_rule(css, scope, "checkbutton", "min-height:%dpx;padding-top:%dpx;padding-bottom:%dpx;",
        c.line_h, top, bottom);
    /* Wrapper nodes do not add a second set of font-based insets. */
    metrics_rule(css, scope, "dropdown", "min-height:0;padding-top:0;padding-bottom:0;");
    top = t.ascent_pad + t.cap_guard + t.pad_v; bottom = t.descent_pad + t.pad_v;
    metrics_rule(css, scope, "notebook > header.top", "min-height:0;padding-top:0;padding-bottom:0;");
    metrics_rule(css, scope, "notebook > header.top tab", "min-height:%dpx;padding-top:%dpx;padding-bottom:%dpx;margin-top:0;margin-bottom:0;",
        t.tab_min_h - top - bottom - 2, top, bottom);
    metrics_rule(css, scope, "notebook > header.top tab button", "min-height:%dpx;padding-top:0;padding-bottom:0;",
        t.line_h);
    top = h.ascent_pad + h.cap_guard + h.pad_v; bottom = h.descent_pad + h.pad_v;
    metrics_rule(css, scope, "button.tio-macro-key,button.tio-hex-latch,.tio-chip",
        "min-height:%dpx;padding-top:%dpx;padding-bottom:%dpx;",
        h.chip_min_h - top - bottom - 2, top, bottom);
    metrics_rule(css, scope, "label.session-status", "min-height:%dpx;padding-top:%dpx;padding-bottom:%dpx;",
        h.line_h, top, bottom);
    metrics_rule(css, scope, ".tio-panel-strip,.tio-composer", "padding:0 %dpx;", c.card_pad);
    metrics_rule(css, scope, ".terminal-frame", "padding-top:0;padding-bottom:0;border-top-width:1px;border-bottom-width:1px;");
    metrics_rule(css, scope, ".tio-card,.settings-card", "padding:%dpx;", c.card_pad);
    metrics_rule(css, scope, ".session-settings", "padding:%dpx 0;", c.row_gap / 2);
    /* Controls in the three single-row strips derive their own native
     * height from full-size ink. Their surrounding frame must not charge the
     * mixed fallback font's full logical line height a second time. */
    char ratio[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_dtostr(ratio, sizeof ratio, c.compact_line_height);
    metrics_rule(css, scope, "tioadaptivebar,notebook > header.top label", "line-height:%s;", ratio);
    metrics_rule(css, scope, "notebook > header.top,notebook > header.top tab,notebook > header.top button,notebook > header.top tab button,"
        "tioadaptivebar button,tioadaptivebar entry,tioadaptivebar dropdown,tioadaptivebar label",
        "min-height:0;padding-top:0;padding-bottom:0;margin-top:0;margin-bottom:0;");
#ifdef __linux__
    /* Transparent vertical entry borders waste height inside the composer frame. */
    metrics_rule(css, scope, "tioadaptivebar.tio-composer > entry",
        "border-top-width:0px;border-bottom-width:0px;");
#endif
    /* Standalone plotter actions retain breathing room, including in overflow. */
    metrics_rule(css, scope, "button.tio-plotter-action,checkbutton.tio-plotter-action",
        "min-height:28px;");
    metrics_rule(css, scope, "button.tio-plotter-action",
        "padding-left:12px;padding-right:12px;");
    metrics_rule(css, scope, "checkbutton.tio-plotter-action",
        "padding-left:4px;padding-right:4px;");
    /* At 1x a menu label's native requisition already includes the raster
     * guard. Let the keycap enclose those pixels without adding them again
     * to the connection strip. Its frame and the label's ink stay intact. */
    if (c.cap_guard)
        metrics_rule(css, scope, "tioadaptivebar.tio-panel-strip > menubutton > button > box > label",
                     "margin-top:-%dpx;margin-bottom:-%dpx;", c.cap_guard, c.cap_guard);
}

static gboolean metrics_update(gpointer data)
{
    MetricsEngine *engine = data;
    engine->idle = 0;
    engine->applying = TRUE;
    engine->scan++;
    GString *css = g_string_new(NULL);
    guint n = g_list_model_get_n_items(engine->windows);
    for (guint i = 0; i < n; i++) {
        GtkWidget *window = g_list_model_get_item(engine->windows, i);
        if (gtk_widget_get_display(window) == engine->display) {
            char *scope = g_object_get_data(G_OBJECT(window), WINDOW_KEY);
            if (!scope) {
                /* Separate windows on 1x/2x monitors must not size each other. */
                scope = g_strdup_printf("tio-metrics-%u", ++engine->next_id);
                g_object_set_data_full(G_OBJECT(window), WINDOW_KEY, scope, g_free);
                g_signal_connect_object(window, "map", G_CALLBACK(tio_ui_adaptive_metrics_refresh),
                                        engine->display, G_CONNECT_SWAPPED);
            }
            if (!gtk_widget_has_css_class(window, scope)) gtk_widget_add_css_class(window, scope);
            metrics_watch_native(engine, window);
            TioUiAdaptiveMetrics base = metrics_sample(window, engine);
            TioUiAdaptiveMetrics m[ROLE_COUNT] = {base, base, base};
            metrics_walk(engine, window, ROLE_NONE, m);
            g_autofree char *selector = g_strconcat("window.", scope, NULL);
            metrics_window_css(css, selector, m);
        }
        g_object_unref(window);
    }
    for (guint i = engine->natives->len; i > 0; i--) {
        NativeWatch *watch = g_ptr_array_index(engine->natives, i - 1);
        if (watch->generation != engine->scan) g_ptr_array_remove_index(engine->natives, i - 1);
    }
    /* Sizing rules never set fonts or palette values. Comparing the output
     * breaks CSS -> layout -> refresh feedback after one settling layout. */
    if (g_strcmp0(engine->css, css->str)) {
        gtk_css_provider_load_from_string(engine->provider, css->str);
        g_free(engine->css);
        engine->css = g_string_free(css, FALSE);
    } else g_string_free(css, TRUE);
    engine->applying = FALSE;
    return G_SOURCE_REMOVE;
}

static void metrics_queue(MetricsEngine *engine)
{
    if (!engine->idle && !engine->applying)
        engine->idle = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, metrics_update, engine, NULL);
}

static void metrics_queue_early(MetricsEngine *engine)
{
    /* First-paint styling must precede GTK resize; routine refresh stays idle.
     * Queue first, then promote the pending source so styling is not duplicated. */
    metrics_queue(engine);
    if (engine->idle) {
        GSource *source = g_main_context_find_source_by_id(NULL, engine->idle);
        if (source) g_source_set_priority(source, GTK_PRIORITY_RESIZE - 1);
    }
}

static void metrics_windows_changed(GListModel *model, guint position, guint removed,
                                    guint added, gpointer data)
{
    (void)removed;
    /* The app window needs first-paint styles; transient dialogs negotiate
     * their current minimum before normal idle restyling. */
    for (guint i = 0; i < added; i++) {
        g_autoptr(GtkWindow) w = g_list_model_get_item(model, position + i);
        if (GTK_IS_APPLICATION_WINDOW(w)) {
            metrics_queue_early(data);
            return;
        }
    }
    metrics_queue(data);
}

static void metrics_engine_free(gpointer data)
{
    MetricsEngine *engine = data;
    if (engine->idle) g_source_remove(engine->idle);
    g_signal_handlers_disconnect_by_data(engine->settings, engine);
    g_signal_handlers_disconnect_by_data(engine->windows, engine);
    g_ptr_array_unref(engine->natives);
    gtk_style_context_remove_provider_for_display(engine->display, GTK_STYLE_PROVIDER(engine->provider));
    g_object_unref(engine->provider);
    g_object_unref(engine->settings);
    g_object_unref(engine->windows);
    g_free(engine->css);
    g_free(engine);
}

void tio_ui_adaptive_metrics_install(GdkDisplay *display)
{
    if (!display) display = gdk_display_get_default();
    if (!display || g_object_get_data(G_OBJECT(display), METRICS_KEY)) return;
    MetricsEngine *engine = g_new0(MetricsEngine, 1);
    engine->display = display;
    engine->settings = g_object_ref(gtk_settings_get_for_display(display));
    engine->windows = g_object_ref(gtk_window_get_toplevels());
    engine->provider = gtk_css_provider_new();
    engine->natives = g_ptr_array_new_with_free_func(native_watch_free);
    engine->generation = 1;
    g_object_set_data_full(G_OBJECT(display), METRICS_KEY, engine, metrics_engine_free);
    /* Above retro widget CSS (+1), below user CSS; leave all palette and focus
     * colors to the application. No font-size rule can feed back into metrics. */
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(engine->provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
    g_signal_connect(engine->settings, "notify", G_CALLBACK(metrics_notify), engine);
    g_signal_connect(engine->windows, "items-changed", G_CALLBACK(metrics_windows_changed), engine);
    metrics_queue_early(engine);
}

void tio_ui_adaptive_metrics_refresh(GdkDisplay *display)
{
    if (!display) display = gdk_display_get_default();
    if (!display) return;
    tio_ui_adaptive_metrics_install(display);
    MetricsEngine *engine = g_object_get_data(G_OBJECT(display), METRICS_KEY);
    engine->generation++;
    metrics_queue(engine);
}
