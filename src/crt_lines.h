/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
typedef struct {
    guint supported, high; /* DTR RTS CTS DSR DCD RI, bits 0..5 */
    gboolean connected, busy;
    guint acknowledged; /* software output state; not physical readback */
} TioCrtLinesState;
typedef struct {
    const char *(*translate)(const char *);
    TioCrtLinesState (*state)(GtkWidget *host);
    void (*command)(GtkWidget *host, guint line, gboolean high);
} TioCrtLinesAdapter;
GtkWidget *tio_crt_lines_new(GtkWidget *host, const TioCrtLinesAdapter *adapter);
/* Call from existing UI tick, also immediately on disconnect/language change. */
void tio_crt_lines_refresh(GtkWidget *controls);
/* Ctrl+Shift+F7/F8/F9: DTR, RTS, Break. */
void tio_crt_lines_keys(GtkWidget *view, GtkWidget *controls);
/* Parse a complete response to tio Ctrl-T L, never a partial/synthetic state. */
gboolean tio_crt_lines_parse_tio(const char *text, guint *high);
