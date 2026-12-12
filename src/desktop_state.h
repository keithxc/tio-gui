/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <errno.h>
#include <libintl.h>
#include <locale.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <json-glib/json-glib.h>
#include <vte/vte.h>

#include "settings.h"
#include "payload.h"
#include "quick_presets.h"
#include "sequence.h"
#include "serial_options.h"
#include "connection_state.h"
#include "analyzer.h"
#include "capture.h"
#include "transfer.h"
#include "modbus_ui.h"
#include "highlighter.h"

#include <glib/gi18n.h>
#include "ui_language.h"
#include "workspace_ui.h"
#include "ui_adaptive_bar.h"
#include "ui_adaptive_controls.h"

#define TIO_GUI_HISTORY_MENU_LIMIT 25

typedef struct _TioApp TioApp;
typedef struct _TioTab TioTab;
typedef struct _TioRawTap TioRawTap;

/* One serial session: its own tio child process, terminal, controls and
   configuration. Only the window chrome around it is shared. */
struct _TioTab {
    TioApp *app;
    TioWorkspaceUi workspace;

    /* The page this session occupies, and the text on its tab. */
    GtkWidget *content;
    GtkLabel *tab_label;

    /* The settings this session is actually running with. A new session
       starts as a copy of TioApp.settings.defaults and may then diverge. */
    TioSessionConfig config;

    GtkDropDown *device_dropdown;
    GtkDropDown *baud_dropdown;
    GtkEntry *custom_baud_entry;
    GtkWidget *refresh_button;
    GtkButton *connect_button;
    GtkLabel *device_label;
    GtkLabel *baud_label;

    /* Advanced settings. */
    GtkCheckButton *timestamp_check;
    GtkCheckButton *log_check;
    GtkWidget *status_led;
    GtkLabel *status_label;
    GtkLabel *session_label;
    GtkButton *clear_terminal_button;

    /* Search. */
    GtkSearchBar *search_bar;
    GtkSearchEntry *search_entry;
    GtkLabel *search_feedback;
    guint search_refresh;
    gboolean search_disposed;
    gchar *search_query_key;
    GtkButton *search_previous_button;
    GtkButton *search_next_button;
    GtkToggleButton *search_case_toggle;
    GtkToggleButton *search_regex_toggle;
    gchar *search_pattern;
    guint32 search_flags;

    /* Terminal. */
    VteTerminal *terminal;
    GtkStack *terminal_stack;
    GtkTextView *highlight_view;
    TioHighlighter *highlighter;
    GtkCheckButton *highlight_toggle;
    GtkButton *scroll_bottom_button;
    gboolean follow_output;
    gboolean pending_output;
    gboolean highlight_follow;
    gboolean highlight_pending;
    gboolean highlight_adjusting;
    gboolean highlight_pointer_down;
    gboolean highlight_selected;
    guint highlight_scroll_tick;
    guint highlight_cursor_timer;
    gboolean highlight_cursor_on;
    gint64 highlight_scroll_time;
    double highlight_scroll_velocity;
    double highlight_scroll_position;

    /* Send bar. */
    GtkMenuButton *history_button;
    GtkPopover *history_popover;
    GtkListBox *history_list;
    GtkButton *history_clear_button;
    GtkLabel *history_empty_label;
    GtkEntry *send_entry;
    GtkDropDown *line_ending_dropdown;
    GtkButton *send_button;
    guint history_cursor;
    gchar *history_draft;
    gboolean history_updating;
    GtkButton *customize_quick_buttons;
    GtkButton *quick_buttons[TIO_GUI_QUICK_BUTTON_COUNT];
    GtkToggleButton *hex_toggle;

    /* Session state. */
    GPid child_pid;
    gchar **spawn_argv;
    gchar *log_path;
    gboolean log_warning_shown;
    gint64 connected_at;
    guint session_timer;

    /* Raw data tap: the bytes tio received, before any display formatting. */
    gchar *socket_path;
    guint64 id;
    guint64 connection_generation;
    TioTransfer *transfer;
    guint transfer_timer;
    GtkDropDown *transfer_protocol;
    GtkEntry *transfer_receive_size;
    GtkSpinButton *transfer_timeout;
    GtkLabel *transfer_status;
    TioCapture *capture;
    GtkSpinButton *capture_part_spin, *capture_time_spin, *capture_keep_spin, *capture_disk_spin;
    GtkButton *capture_button;
    GtkLabel *capture_label;
    guint capture_timer, deferred_close_timer;
    gboolean spawn_pending, close_requested;
    gchar *running_metadata;
    TioLogModel *log_model;
    GtkWidget *analyzer_window;
    GtkWidget *sequence_window;
    GtkWidget *quick_window;
    TioSequenceRunner *sequence_runner;
    gboolean sequence_paused;
    guint quick_send_timer;
    GByteArray *quick_pending;
    TioRawTap *raw;
    guint raw_connect_timer;
    guint raw_connect_attempts;
    guint64 rx_bytes;
    guint64 rx_lines;
    guint64 rx_bytes_at_tick;
    guint64 rx_rate;

    /* Per-connection controls. These belong to the session, not the
       window: each tab configures its own link and its own logging. */
    GtkWidget *session_settings_card;
    GtkWidget *session_settings_expander;
    GtkLabel *session_section_label;
    GtkLabel *connection_section_label;
    GtkBox *connection_settings_box;
    GtkLabel *timestamp_format_label;
    GtkLabel *timestamp_format_hint;
    GtkLabel *timestamp_preview_label;
    GtkDropDown *log_filename_dropdown;
    GtkLabel *log_filename_format_label;
    GtkLabel *log_filename_preview_label;
    GtkMenuButton *profile_button;
    GtkPopover *profile_popover;
    GtkListBox *profile_list;
    GtkLabel *profile_empty_label;
    GtkButton *profile_save_button;
    GtkButton *profile_update_button;
    GtkButton *profile_duplicate_button;
    GtkButton *profile_delete_button;
    GtkDropDown *data_bits_dropdown;
    GtkDropDown *stop_bits_dropdown;
    GtkDropDown *parity_dropdown;
    GtkDropDown *flow_dropdown;
    GtkLabel *data_bits_label;
    GtkLabel *stop_bits_label;
    GtkLabel *parity_label;
    GtkLabel *flow_label;
    GtkLabel *output_delay_label;
    GtkLabel *output_line_delay_label;
    GtkCheckButton *reconnect_check, *connection_notify_check, *connection_sound_check;
    GtkDropDown *auto_connect_dropdown;
    GtkEntry *exclude_devices_entry, *exclude_drivers_entry, *exclude_tids_entry;
    gboolean observed_connected, ever_connected, connection_checked;
    guint reconnect_count;
    gchar *observed_device, *disconnect_reason;
    GtkDropDown *dtr_default, *rts_default;
    GtkSpinButton *line_pulse_spin;
    GtkCheckButton *rs485_check;
    GtkEntry *rs485_entry;
    guint line_command_timer;
    guint line_command_attempts;
    gchar *line_command_path;
    GPtrArray *line_script_paths;
    GtkSpinButton *output_delay_spin;
    GtkSpinButton *output_line_delay_spin;
    GtkCheckButton *local_echo_check;
    GtkDropDown *timestamp_format_dropdown;
    GtkCheckButton *log_append_check;
    GtkCheckButton *log_strip_check;
    GtkEntry *log_directory_entry;
    GtkButton *choose_log_directory_button;
    GtkEntry *log_file_entry;
    GtkButton *open_log_directory_button;
    gchar *pending_profile_delete;
};

/* The window and everything there is exactly one of, no matter how many
   sessions are open. */
struct _TioApp {
    GtkWidget *window;

    /* Application menu. */
    GtkMenuButton *settings_button;
    GtkPopover *settings_popover;
    GtkDropDown *theme_dropdown;
    GtkLabel *settings_title_label;
    GtkLabel *appearance_section_label;
    GtkLabel *backup_section_label;
    GtkLabel *about_section_label;
    GtkLabel *theme_label;
    GtkLabel *about_description_label;
    GtkLabel *update_available_label;
    GtkButton *download_update_button;
    GtkLabel *version_label;
    GtkButton *github_button;
    GtkButton *export_settings_button;
    GtkButton *import_settings_button;

    /* Global settings, in the popover. */
    GtkLabel *general_section_label;
    GtkBox *general_settings_box;
    GtkDropDown *language_dropdown;
    GtkLabel *language_label;
    GtkLabel *log_warning_label;
    GtkSpinButton *log_warning_spin;
    GtkCheckButton *show_all_ttys_check;
    GtkCheckButton *restore_tabs_check, *crt_mouse_check;

    /* Status. */
    gboolean retranslating;
    gboolean update_check_started;
    gchar *update_url;
    gchar *latest_version;

    /* Quick buttons. */
    guint settings_preview_timer;
    gint64 preview_started_at;
    TioSettings settings;

    guint close_capture_timer;
    gboolean close_confirmed, close_dialog_pending, close_settings_saved;
    GtkButton *new_tab_button;
    GtkNotebook *notebook;
    GPtrArray *tabs; /* TioTab *, in page order */

    /* The session the window is currently showing. */
    TioTab *active;
};
