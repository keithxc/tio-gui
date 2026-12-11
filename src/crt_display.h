/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include "serial_frame.h"
#include "settings.h"
typedef struct _TioCrtDisplay TioCrtDisplay;
typedef const char *(*TioDisplayTranslate)(const char *);
/* UI thread only. State is owned by page; call detach before freeing backend.
 * source supplies a bounded plain snapshot and viewport line, not live bytes. */
typedef gchar *(*TioDisplaySnapshot)(gpointer backend, gint *top_line);
typedef void (*TioDisplayLive)(gpointer backend, guint mode, gboolean bottom);
TioCrtDisplay *tio_crt_display_attach(GtkWidget *page, GtkStack *stack, GtkBox *controls,
    TioDisplayTranslate translate, TioDisplaySnapshot snapshot, TioDisplayLive live, gpointer backend);
/* Append the shared workspace actions in reading order. Clear and Lines must
 * be unparented. Repeated calls leave the installed controls in place. */
void tio_crt_display_set_toolbar(TioCrtDisplay *display, GtkWidget *toolbar, GtkWidget *clear, GtkWidget *lines);
/* Stable values: Text=0, HEX=1, HEX+ASCII=2. Text backend options stay independent. */
guint tio_crt_display_mode(TioCrtDisplay *display);
void tio_crt_display_set_mode(TioCrtDisplay *display, guint mode);
void tio_crt_display_detach(GtkWidget *page);
TioCrtDisplay *tio_crt_display_get(GtkWidget *page);
void tio_crt_display_pause(TioCrtDisplay *display, gboolean pause);
gboolean tio_crt_display_paused(TioCrtDisplay *display);
/* UI thread only. Clear retained HEX/dual rows and the frozen snapshot, reset
 * line/pending counts and resume the display. Preserve cumulative session RX/TX
 * totals and throughput sampling/rates. The caller clears its live Text backend
 * separately; this function does not erase or reset that backend. */
void tio_crt_display_clear(TioCrtDisplay *display);
GtkTextView *tio_crt_display_active_view(TioCrtDisplay *display);
/* Restore the binary or frozen page after a backend toggles its Text view. */
void tio_crt_display_reselect(TioCrtDisplay *display);
void tio_crt_display_feed(TioCrtDisplay *display, TioFrameDirection direction,
                        const guint8 *bytes, gsize length, gint64 arrival_us);
void tio_crt_display_tick(TioCrtDisplay *display, const TioSessionConfig *config, gint64 now);
/* Bound a text-view snapshot around its current viewport, including a partial
 * long line. This does not alter the source buffer, selection or terminal. */
gchar *tio_crt_display_snapshot_text(GtkTextView *view, gint *top_line);
