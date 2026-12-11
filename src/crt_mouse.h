/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include "crt_lines.h"
/* Reusable GTK adapter, including the Windows console. Every callback resolves
 * host -> live tab again. No asynchronous operation retains a borrowed tab. */
typedef struct {
    const char *(*translate)(const char *id);
    guint64 (*generation)(GtkWidget *host);
    gboolean (*connected)(GtkWidget *host);
    gboolean (*enabled)(GtkWidget *host);
    /* Exact selected text bytes. Return NULL for formatted HEX/dual columns
     * unless the display can map the selection back to the original bytes. */
    GBytes *(*selection)(GtkWidget *host);
    gchar *(*text)(GtkWidget *host);
    void (*paste)(GtkWidget *host, guint64 generation, const char *text);
    void (*select_all)(GtkWidget *host);
    void (*clear)(GtkWidget *host);
    gboolean (*paused)(GtkWidget *host);
    void (*pause)(GtkWidget *host, gboolean paused);
    void (*status)(GtkWidget *host, const char *message);
    TioCrtLinesAdapter lines; /* optional hardware section */
    GtkWidget *(*active_view)(GtkWidget *host); /* optional, filters hidden views */
    gboolean paste_handles_confirmation; /* native bracketed-paste policy */
} TioCrtMouseAdapter;
void tio_crt_mouse_attach(GtkWidget *view, GtkWidget *host, const TioCrtMouseAdapter *adapter);
gchar *tio_crt_mouse_hex(GBytes *bytes);
/* Decode only fully selected byte cells of shared HEX/dual rows; metadata and
 * duplicate ASCII columns never become bytes. Partial nibbles are unavailable. */
GBytes *tio_crt_mouse_selected_bytes(GtkTextView *view, gboolean formatted);
/* Coordinator binds active to Settings.crt_mouse and its normal save path. */
GtkWidget *tio_crt_mouse_preference(gboolean active, const char *(*translate)(const char *),
                                   GCallback toggled, gpointer data);
