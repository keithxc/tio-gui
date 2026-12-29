/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

G_BEGIN_DECLS

/* GTK logical pixels, never multiplied by monitor scale. Minimum heights
 * include vertical padding and a two-pixel border; GTK CSS uses content-box
 * minima, so the provider subtracts those insets when emitting its rules. */
typedef struct {
    double scale;
    int line_h, ascent_pad, descent_pad, cap_guard, pad_v, strip_pad_v;
    int ctrl_min_h, tab_min_h, chip_min_h, row_gap, card_pad;
    double compact_line_height; /* Retained metric for single-row chrome callers. */
} TioUiAdaptiveMetrics;

/* GTK main thread only. Measures the effective CSS/Pango font, mixed-script
 * fallback and (for labels) actual text/attributes. Safe before installation. */
TioUiAdaptiveMetrics tio_ui_adaptive_metrics_measure(GtkWidget *widget);

/* Idempotent, display-owned. The retro theme installs this automatically.
 * Existing/new windows, their font contexts, surface scale and GTK settings
 * are observed without starting a timer or a continuously updating clock. */
void tio_ui_adaptive_metrics_install(GdkDisplay *display);

/* Optional invalidation for external font-map changes; ordinary GTK font,
 * CSS, theme and scale changes invalidate the provider through GTK. Call after
 * switching the application translation catalog.
 * NULL selects the default display. Refreshes coalesce in one idle. */
void tio_ui_adaptive_metrics_refresh(GdkDisplay *display);

G_END_DECLS
