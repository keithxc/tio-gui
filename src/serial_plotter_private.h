/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "serial_plotter.h"
#include "serial_plotter_core.h"
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#else
#include "ui_language.h"
#endif

typedef struct {
    gpointer owner;
    TioPlotterModel *model;
    GtkWindow *window;
    GtkWidget *plot;
    GtkLabel *status, *readout;
    GtkCheckButton *channel[TIO_PLOTTER_CHANNELS], *automatic, *freeze;
    GtkSpinButton *minimum, *maximum;
    guint mask, limit;
    double low, high, pointer_x, pointer_y;
    gboolean auto_y, pointer, dirty;
    gint64 last_refresh;
} TioPlotterView;

void tio_plotter_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data);
void tio_plotter_render(TioPlotterView *view, cairo_t *cr, int width, int height, gboolean pointer);
double tio_plotter_point_y(double value, double low, double high, double y, double height);
void tio_plotter_readout(TioPlotterView *view);
gboolean tio_plotter_key_pressed(GtkEventControllerKey *controller, guint keyval,
                                 guint keycode, GdkModifierType state, gpointer data);
void tio_plotter_swatch(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data);
void tio_plotter_export(TioPlotterView *view);
