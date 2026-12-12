/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
/* Private POSIX console state and cross-module/harness contracts.
 * workspace_ui.h also includes the display-wide console theme.
 * Only native_console_app.c may install CSS or apply/sync that palette. */
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <errno.h>
#include <stdio.h>
#include "log_io.h"
#include <stdlib.h>
#include <string.h>
#include <glib/gi18n.h>
#include "native_i18n.h"
#include "native_serial.h"
#include "settings.h"
#include "highlighter.h"
#include "payload.h"
#include "sequence.h"
#include "quick_presets.h"
#include "capture.h"
#include "analyzer.h"
#include "transfer.h"
#include "native_bridge.h"
#include "serial_format.h"
#include "modbus_ui.h"
#include "native_terminal.h"
#include "workspace_ui.h"
#include "ui_adaptive_bar.h"
#include "ui_adaptive_controls.h"
#include "macos_window.h"

typedef struct _App App;
typedef struct {
    App *app;
    guint64 id;
    TioWorkspaceUi workspace;
    TioConnectionUi connection;
    TioQuickUi quick;
    GtkSearchBar *search_bar;
    GtkWindow *quick_window;
    GtkButton *send_button;
    GtkWidget *bottom_button;
    GtkWidget *page, *controls, *advanced, *search_row, *settings_actions, *status_led;
    GtkStack *settings_stack;
    GtkLabel *title, *status, *counts;
    GtkEntry *device, *baud, *send, *log_path, *profile;
    GtkDropDown *saved_profiles, *auto_connect;
    GtkEntry *exclude_devices;
    GtkCheckButton *connection_notify, *connection_sound;
    guint reconnect_count;
    GtkDropDown *ports, *bits, *stops, *parity, *flow, *ending;
    GtkCheckButton *reconnect, *echo, *hex_tx, *logging, *follow;
    GtkButton *connect;
    GtkTextView *view;
    GtkSearchEntry *search;
    GtkToggleButton *search_case, *search_regex, *hex_rx;
    GtkLabel *search_feedback;
    guint search_refresh;
    gboolean searching;
    gchar *search_query_key;
    GtkScrolledWindow *scroll;
    GtkEntry *quick_text[4], *quick_label[4];
    GtkDropDown *quick_mode[4];
    GtkDropDown *quick_ending[4];
    TioHighlighter *highlighter;
    TioNativeSerial *serial;
    guint session_baud, session_frame_bits;
    TioNativeTerminal *terminal;
    GtkStack *console_stack;
    GtkCheckButton *highlight_toggle;
    TioSessionConfig config;
    guint timer, hex_column;
    guint64 rx, tx, shown_rx, shown_tx;
    gboolean connected, closing, stopping, refreshing, shown_counts;
    TioLogWriter *log;
    guint64 connection_generation;
    gboolean ever_connected, log_error, log_closing, log_started;
    guint64 log_dropped;
    gboolean log_io_error;
    TioSequenceRunner *sequence_runner;
    gboolean sequence_paused;
    guint quick_send_timer;
    GBytes *quick_pending;
    GtkWidget *sequence_window, *analyzer_window, *modbus_window;
    TioLogModel *log_model;
    TioCapture *capture;
    TioTransfer *transfer;
    TioNativeBridge *bridge;
    gint64 transfer_drain_deadline;
    gboolean transfer_drain_failed;
    GtkDropDown *transfer_protocol;
    GtkEntry *transfer_receive_size;
    GtkSpinButton *transfer_timeout;
    GtkLabel *transfer_status;
    GtkDropDown *quick_crc[4], *timestamp_format, *dtr_default, *rts_default;
    GtkLabel *quick_preview[4], *quick_status;
    GtkButton *quick_save_button;
    GtkSpinButton *quick_delay[4], *pulse_ms, *byte_delay, *line_delay;
    GtkCheckButton *timestamps, *log_append, *log_strip;
    GtkSpinButton *capture_part_spin, *capture_time_spin, *capture_keep_spin, *capture_disk_spin;
    GtkButton *capture_button;
    GtkLabel *capture_label;
    guint capture_timer;
    TioSerialFormat display_format, log_format;
    gboolean display_line_start;
    gint64 started_us, last_line_us;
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
    guint64 next_id;
    GtkDropDown *theme, *language;
    GtkSpinButton *font_size;
    GtkCheckButton *restore_tabs, *crt_mouse_check;
    guint system_theme_timer, quit_timer;
};

void tio_native_console_activate(GtkApplication *application, gpointer data);
void tio_native_console_append(GtkWidget *box, GtkWidget *widget);
void tio_native_console_back_to_bottom(GtkButton *button_, gpointer data);
int tio_native_console_run(int argc, char **argv);
GtkWidget *tio_native_console_button(GtkWidget *box, const char *label, GCallback callback, gpointer data);
GtkCheckButton *tio_native_console_check(GtkWidget *box, const char *label, gboolean active);
gboolean tio_native_console_checked(GtkCheckButton *b);
guint tio_native_console_choice(GtkDropDown *d);
void tio_native_console_clear_clicked(GtkButton *b, gpointer data);
void tio_native_console_committed(GtkIMContext *context, const char *value, gpointer data);
void tio_native_console_connect_clicked(GtkButton *button_, gpointer data);
void tio_native_console_connection_sensitive(Tab *tab, gboolean sensitive);
GtkDropDown *tio_native_console_dropdown(GtkWidget *box, const char *label, const char *const *items, guint selected);
gboolean tio_native_console_ensure_settings_directory(App *app, GError **error);
const char *tio_native_console_entry(GtkEntry *e);
GtkEntry *tio_native_console_field(GtkWidget *box, const char *label, const char *value, int width);
void tio_native_console_follow_bottom(Tab *tab);
void tio_native_console_follow_changed(GtkCheckButton *button_, gpointer data);
void tio_native_console_grid_row(GtkWidget *grid, int top, const char *caption, GtkWidget *widget);
void tio_native_console_highlight_changed(GtkCheckButton *b, gpointer data);
gboolean tio_native_console_import_settings(App *app, const char *path, GError **error);
void tio_native_console_input_focus_enter(GtkEventControllerFocus *controller, gpointer data);
void tio_native_console_input_focus_leave(GtkEventControllerFocus *controller, gpointer data);
void tio_native_console_paste_text(GtkWidget *page, guint64 generation, const char *text);
gboolean tio_native_console_key_pressed(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state, gpointer data);
void tio_native_console_line_clicked(GtkButton *b, gpointer data);
void tio_native_console_log_choose(GtkButton *b, gpointer data);
#ifdef __APPLE__
gboolean tio_native_console_macos_system_dark(void);
#endif
void tio_native_console_native_language(const char *language);
void tio_native_console_native_theme(App *app);
void tio_native_console_new_tab(App *app, const TioSessionConfig *config);
#if defined(G_OS_WIN32) || defined(__APPLE__)
gboolean tio_native_console_poll_system_theme(gpointer data);
#endif
void tio_native_console_port_selected(GObject *object, GParamSpec *pspec, gpointer data);
void tio_native_console_profile_delete(GtkButton *b, gpointer data);
void tio_native_console_profile_load(GtkButton *b, gpointer data);
void tio_native_console_profile_save(GtkButton *b, gpointer data);
void tio_native_console_profiles_refresh(Tab *tab);
void tio_native_console_profiles_selected(GObject *object, GParamSpec *spec, gpointer data);
void tio_native_console_pulse_clicked(GtkButton *button_, gpointer data);
void tio_native_console_quit(App *app);
void tio_native_console_refresh_clicked(GtkButton *b, gpointer data);
void tio_native_console_remove_tab(Tab *tab);
void tio_native_console_replace(gchar **destination, const char *value);
GtkWidget *tio_native_console_row(void);
gboolean tio_native_console_save(App *app, GError **error);
gboolean tio_native_console_scroll_console(GtkEventControllerScroll *controller, double dx, double dy, gpointer data);
void tio_native_console_search_changed(GtkWidget *widget, gpointer data);
gboolean tio_native_console_search_key(GtkEventControllerKey *controller, guint key, guint code,
                           GdkModifierType state, gpointer data);
void tio_native_console_search_mode_changed(GObject *object, GParamSpec *pspec, gpointer data);
void tio_native_console_search_next(GtkWidget *widget, gpointer data);
void tio_native_console_search_previous(GtkWidget *widget, gpointer data);
void tio_native_console_selection_changed(GObject *buffer, GParamSpec *spec, gpointer data);
gboolean tio_native_console_send_bytes(Tab *tab, GBytes *bytes);
void tio_native_console_send_clicked(GtkWidget *widget, gpointer data);
void tio_native_console_send_literal(Tab *tab, const char *value);
void tio_native_console_serial_search(Tab *tab, gboolean forward, gboolean reset);
void tio_native_console_serial_search_buffer_changed(GtkTextBuffer *buffer, gpointer data);
void tio_native_console_set_status(Tab *tab, const char *text);
void tio_native_console_setup_terminal_input(Tab *tab, GtkTextView *view);
void tio_native_console_show_search(GtkButton *button, gpointer data);
void tio_native_console_snapshot(Tab *tab);
void tio_native_console_snapshot_settings(App *app);
gboolean tio_native_console_stop_tab(Tab *tab);
void tio_native_console_tab_free(Tab *tab);
void tio_native_console_tabs_reordered(GtkNotebook *notebook, GtkWidget *child, guint page, gpointer data);
void tio_native_console_terminal_output(const char *data, gsize length, gpointer user);
void tio_native_console_text(GtkEntry *e, const char *value);
gboolean tio_native_console_tick(gpointer data);
void tio_native_console_translate_widgets(GtkWidget *widget);
void tio_native_console_font(GtkWidget *widget, guint points);
