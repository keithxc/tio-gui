/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

G_BEGIN_DECLS

/* GTK main thread only. host is the serial session's page, never the app-wide
 * window. Reopening presents the same session-local, bounded history. Closed
 * windows skip RX; an incomplete line is discarded at each close/open boundary.
 * Freeze pauses plot capture only; it never pauses serial RX or the terminal.
 * The returned window is borrowed. Destroying host destroys its plotter. */
void tio_plotter_feed(GtkWidget *host, const guint8 *data, gsize len);
GtkWindow *tio_plotter_open(GtkWidget *host, GtkWindow *parent);

G_END_DECLS
