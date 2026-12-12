/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
/* Private state shared only by the independently compiled Windows console. */
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <errno.h>
#include <stdio.h>
#include "log_io.h"
#include <stdlib.h>
#include <string.h>
#include <glib/gi18n.h>

/* Define translation before workspace_ui.h and its inline widget builders. */
const char *windows_console_native_translate(const char *id) G_GNUC_FORMAT(1);
#undef _
#define _(id) windows_console_native_translate(id)
#include "native_serial.h"
#include "settings.h"
#include "highlighter.h"
#include "payload.h"
#include "workspace_ui.h"
#include "ui_adaptive_bar.h"
#include "ui_adaptive_controls.h"
#include "sequence.h"

typedef struct _App App;
typedef struct _TioCapture TioCapture;
typedef struct {
    App *app;
    TioWorkspaceUi workspace;
    TioConnectionUi connection;
    GtkSearchBar *search_bar;
    GtkButton *send_button;
    GtkWidget *bottom_button;
    GtkWidget *page, *controls, *advanced, *search_row, *status_led;
    GtkLabel *title, *status, *counts;
    GtkEntry *device, *baud, *send, *log_path, *profile;
    GtkDropDown *ports, *bits, *stops, *parity, *flow, *ending;
    GtkCheckButton *reconnect, *echo, *logging, *follow;
    GtkButton *connect;
    GtkDropDown *dtr_default, *rts_default;
    GtkTextView *view;
    GtkStack *display_stack;
    GtkWidget *live_console;
    GtkWidget *line_controls;
    GtkSearchEntry *search;
    GtkToggleButton *search_case, *search_regex;
    GtkLabel *search_feedback;
    guint search_refresh;
    gboolean searching;
    gchar *search_query_key;
    GtkScrolledWindow *scroll;
    TioHighlighter *highlighter;
    TioNativeSerial *serial;
    TioSessionConfig config;
    guint timer;
    guint64 rx, tx, shown_rx, shown_tx;
    gboolean connected, closing, stopping, refreshing, shown_counts;
    TioLogWriter *log;
    guint64 connection_generation, log_generation;
    gboolean ever_connected, log_error, log_closing, log_started;
    guint64 log_dropped;
    gboolean log_io_error;
    TioSequenceRunner *sequence_runner;
    gboolean sequence_paused;
    guint quick_send_timer;
    GtkWidget *sequence_window;
    GCancellable *dialogs;
    guint display_mode;
    TioCapture *capture;
    gint64 capture_started;
    gboolean capture_closing, capture_alert;
    gchar *capture_error;
} Tab;
typedef Tab TioTab;
struct _App {
    GtkApplication *application;
    GtkWindow *window;
    GtkNotebook *notebook;
    GPtrArray *tabs;
    TioSettings settings;
    gchar *settings_path;
    gboolean closing, translating;
    GtkDropDown *theme, *language;
    guint system_theme_timer;
};

static inline void set_status(Tab *tab, const char *text) { tio_ui_set_label_if_changed(tab->status, text); }
static inline const char *entry(GtkEntry *e) { return gtk_editable_get_text(GTK_EDITABLE(e)); }
static inline void text(GtkEntry *e, const char *value) { gtk_editable_set_text(GTK_EDITABLE(e), value ? value : ""); }
static inline guint choice(GtkDropDown *d) { return gtk_drop_down_get_selected(d); }
static inline gboolean checked(GtkCheckButton *b) { return gtk_check_button_get_active(b); }
static inline void replace(gchar **destination, const char *value) { g_free(*destination); *destination = g_strdup(value); }
static inline void append(GtkWidget *box, GtkWidget *widget) { gtk_box_append(GTK_BOX(box), widget); }
static inline GtkWidget *row(void) { return tio_ui_row(8); }
