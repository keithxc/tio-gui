/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#ifndef _
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#else
#include "ui_language.h"
#endif
#endif
#include "retro_theme.h"
#include "window_chrome.h"
#include "ui_wrap_layout.h"
#include "ui_adaptive_bar.h"
#include "ui_adaptive_controls.h"
#include "tab_caption.h"

/* The application workspace is shared by tio/VTE and native serial backends.
 * Capabilities remove actions; backends never choose a different row/order/style. */
typedef struct {
    GtkWidget *root, *toolbar, *options, *advanced, *search, *console, *side, *send, *quick;
    GtkWidget *clear, *lines;
} TioWorkspaceUi;
typedef struct {
    GtkLabel *device_label, *baud_label;
    GtkDropDown *device, *baud;
    GtkEntry *custom_baud;
    GtkButton *refresh, *connect;
    GtkWidget *status_led;
} TioConnectionUi;
typedef struct {
    GtkEntry *entry;
    GtkDropDown *ending;
    GtkButton *send;
    GtkMenuButton *history;
} TioSendUi;
typedef struct {
    GtkButton *buttons[4], *customize, *sequences, *analyze;
    GtkToggleButton *hex;
} TioQuickUi;
typedef struct {
    GtkSearchBar *bar;
    GtkSearchEntry *entry;
    GtkButton *previous, *next;
    GtkToggleButton *match_case, *regex;
    GtkLabel *feedback;
} TioSearchUi;
static const char *const tio_ui_baud_rates[] = {
    "9600", "19200", "38400", "57600", "115200", "230400", "460800", "921600", "1500000", NULL
};
#define TIO_UI_CUSTOM_BAUD (G_N_ELEMENTS(tio_ui_baud_rates) - 1)
static inline GtkWidget *tio_ui_row(int spacing)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, spacing);
    gtk_widget_add_css_class(row, "compact-controls"); return row;
}
static inline void tio_ui_margins(GtkWidget *widget, int margin)
{
    gtk_widget_set_margin_start(widget, margin); gtk_widget_set_margin_end(widget, margin);
    gtk_widget_set_margin_top(widget, margin); gtk_widget_set_margin_bottom(widget, margin);
}
/* A translated string can have multiple source IDs. Attach the ID to the
 * property when constructing the widget, before GTK copies the string. */
static inline GtkWidget *tio_ui_message(GtkWidget *widget, const char *property, const char *id)
{
    g_object_set_data(G_OBJECT(widget), property, (gpointer)id);
    return widget;
}
static inline GtkWidget *tio_ui_label(const char *id)
{
    return tio_ui_message(gtk_label_new(_(id)), "i18n-label", id);
}
static inline void tio_ui_connection_label(GtkButton *button, gboolean active)
{
    const char *id = active ? "Disconnect" : "Connect";
    tio_ui_message(GTK_WIDGET(button), "i18n-label", id);
    gtk_button_set_label(button, _(id));
}
static inline TioWorkspaceUi tio_workspace_ui_new(void)
{
    TioWorkspaceUi ui = {0};
    ui.root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_start(ui.root, 8); gtk_widget_set_margin_end(ui.root, 8);
    gtk_widget_set_margin_top(ui.root, 6); gtk_widget_set_margin_bottom(ui.root, 8);
    ui.toolbar = tio_adaptive_bar_new(6); gtk_widget_add_css_class(ui.toolbar, "tio-panel-strip");
    ui.options = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    ui.advanced = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    ui.search = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    ui.console = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *instruments = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    ui.side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_visible(ui.side, FALSE);
    gtk_widget_set_hexpand(ui.console, TRUE);
    gtk_box_append(GTK_BOX(instruments), ui.console);
    gtk_box_append(GTK_BOX(instruments), ui.side);
    ui.send = tio_adaptive_bar_new(6); ui.quick = tio_adaptive_wrap_box_new(6);
    g_object_set_data(G_OBJECT(ui.root), "tio-send-bar", ui.send);
    GtkWidget *lines = tio_ui_message(gtk_menu_button_new(), "i18n-label", "Lines / Options");
    gtk_menu_button_set_label(GTK_MENU_BUTTON(lines), _("Lines / Options"));
    gtk_widget_add_css_class(lines, "tio-lines-options");
    gtk_widget_set_tooltip_text(lines, _("Serial lines and connection options"));
    tio_ui_message(lines, "i18n-tooltip", "Serial lines and connection options");
    GtkWidget *popover = gtk_popover_new();
    tio_ui_margins(ui.options, 6);
    GtkWidget *options_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(options_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(options_scroll), TRUE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(options_scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(options_scroll), 420);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(options_scroll), tio_ui_clamp_width(ui.options, 540));
    gtk_popover_set_child(GTK_POPOVER(popover), options_scroll);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(lines), popover);
    ui.lines = lines;
    ui.clear = tio_ui_message(gtk_button_new_with_label(_("Clear")), "i18n-label", "Clear");
    const char *clear_hint = "Clear the terminal and its scrollback history";
    gtk_widget_set_tooltip_text(ui.clear, _(clear_hint));
    tio_ui_message(ui.clear, "i18n-tooltip", clear_hint);
    /* The display backend installs these after Pause in the completed bar.
     * Standalone workspaces also own their unparented controls. */
    g_object_set_data_full(G_OBJECT(ui.toolbar), "tio-lines-options", g_object_ref_sink(lines), g_object_unref);
    g_object_set_data_full(G_OBJECT(ui.toolbar), "tio-clear", g_object_ref_sink(ui.clear), g_object_unref);
    GtkWidget *commands = tio_ui_message(gtk_toggle_button_new_with_label(_("Commands")), "i18n-label", "Commands");
    gtk_widget_add_css_class(commands, "tio-commands-toggle");
    gtk_widget_set_tooltip_text(commands, _("Quick commands"));
    tio_ui_message(commands, "i18n-tooltip", "Quick commands");
    g_object_bind_property(commands, "active", ui.quick, "visible", G_BINDING_SYNC_CREATE);
    g_object_set_data(G_OBJECT(ui.quick), "tio-commands-toggle", commands);
    g_object_set_data(G_OBJECT(ui.send), "tio-commands-toggle", commands);
    g_object_set_data_full(G_OBJECT(ui.send), "tio-pending-commands-toggle",
                           g_object_ref_sink(commands), g_object_unref);
    gtk_widget_add_css_class(ui.send, "tio-composer");
    GtkWidget *rows[] = {ui.toolbar, ui.advanced, ui.search, instruments, ui.send, ui.quick};
    for (guint i = 0; i < G_N_ELEMENTS(rows); i++) gtk_box_append(GTK_BOX(ui.root), rows[i]);
    /* Invisible optional slots must not introduce empty rows/gaps. */
    gtk_widget_set_visible(ui.advanced, FALSE); gtk_widget_set_visible(ui.search, FALSE);
    gtk_widget_set_vexpand(ui.console, TRUE); return ui;
}
static inline void tio_ui_set_label_if_changed(GtkLabel *label, const char *text)
{
    const char *value = text ? text : "";
    if (g_strcmp0(gtk_label_get_text(label), value) != 0) {
        g_object_set_data(G_OBJECT(label), "i18n-device", NULL);
        gtk_label_set_text(label, value);
    }
}
/* A connection status combines a device chosen by the user and a protocol
 * event. Keep the two parts separate for a live language switch. */
static inline void tio_ui_device_status(GtkLabel *label, const char *device, const char *message)
{
    g_autofree gchar *text = g_strdup_printf("%s — %s", device, _(message));
    tio_ui_set_label_if_changed(label, text);
    g_object_set_data_full(G_OBJECT(label), "i18n-device", g_strdup(device), g_free);
    g_object_set_data_full(G_OBJECT(label), "i18n-event", g_strdup(message), g_free);
}
static inline void tio_ui_set_tooltip_if_changed(GtkWidget *widget, const char *text)
{
    if (g_strcmp0(gtk_widget_get_tooltip_text(widget), text) != 0)
        gtk_widget_set_tooltip_text(widget, text);
}
static inline void tio_ui_set_sensitive_if_changed(GtkWidget *widget, gboolean sensitive)
{
    if (gtk_widget_get_sensitive(widget) != sensitive)
        gtk_widget_set_sensitive(widget, sensitive);
}
static inline void tio_ui_set_button_label_if_changed(GtkButton *button, const char *text)
{
    const char *value = text ? text : "";
    if (g_strcmp0(gtk_button_get_label(button), value) != 0)
        gtk_button_set_label(button, value);
}
static inline gboolean tio_ui_at_bottom(GtkAdjustment *a)
{
    if (!a) return TRUE;
    return gtk_adjustment_get_value(a) >=
        MAX(0.0, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a)) - 1.5;
}
static inline void tio_ui_scroll_text_to_bottom(GtkTextView *view, gboolean *guard)
{
    if (!view || (guard && *guard)) return;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    GtkTextIter end; GdkRectangle rect;
    gtk_text_buffer_get_end_iter(buffer, &end);
    gtk_text_view_get_iter_location(view, &end, &rect);
    GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(view));
    if (!a) return;
    double target = MAX(0.0, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a));
    if (guard) *guard = TRUE;
    if (gtk_adjustment_get_value(a) != target) gtk_adjustment_set_value(a, target);
    if (guard) *guard = FALSE;
}
static inline void tio_ui_sync_string_dropdown(GtkDropDown *dropdown, GtkStringList *list, guint target)
{
    GListModel *current = gtk_drop_down_get_model(dropdown);
    guint count = g_list_model_get_n_items(G_LIST_MODEL(list));
    gboolean same = GTK_IS_STRING_LIST(current) && g_list_model_get_n_items(current) == count;
    for (guint i = 0; same && i < count; i++)
        same = g_strcmp0(gtk_string_list_get_string(GTK_STRING_LIST(current), i),
                         gtk_string_list_get_string(list, i)) == 0;
    if (!same) gtk_drop_down_set_model(dropdown, G_LIST_MODEL(list));
    if (gtk_drop_down_get_selected(dropdown) != target)
        gtk_drop_down_set_selected(dropdown, target);
}
#include "workspace_scroll.h"

static inline void tio_ui_wrap_string_dropdown(GtkDropDown *dropdown)
{ tio_adaptive_dropdown_configure(dropdown, TRUE); }
static inline TioConnectionUi tio_connection_ui_new(GtkWidget *row)
{
    TioConnectionUi ui = {0};
    ui.device_label = GTK_LABEL(tio_ui_label("Device"));
    ui.device = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(NULL));
    tio_ui_wrap_string_dropdown(ui.device);
    gtk_widget_set_hexpand(GTK_WIDGET(ui.device), TRUE);
    ui.refresh = GTK_BUTTON(gtk_button_new_from_icon_name("view-refresh-symbolic"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(ui.refresh), _("Refresh serial devices"));
    tio_ui_message(GTK_WIDGET(ui.refresh), "i18n-tooltip", "Refresh serial devices");
    ui.baud_label = GTK_LABEL(tio_ui_label("Baud"));
    GtkStringList *rates = gtk_string_list_new(tio_ui_baud_rates);
    gtk_string_list_append(rates, _("Custom…"));
    ui.baud = GTK_DROP_DOWN(gtk_drop_down_new(G_LIST_MODEL(rates), NULL));
    tio_adaptive_dropdown_configure(ui.baud, FALSE);
    g_autofree gchar *custom_row = g_strdup_printf("i18n-choice-%u", (guint)TIO_UI_CUSTOM_BAUD);
    tio_ui_message(GTK_WIDGET(ui.baud), custom_row, "Custom…");
    ui.custom_baud = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(ui.custom_baud, _("Custom baud"));
    gtk_entry_set_input_purpose(ui.custom_baud, GTK_INPUT_PURPOSE_DIGITS);
    gtk_entry_set_max_length(ui.custom_baud, 10); gtk_editable_set_width_chars(GTK_EDITABLE(ui.custom_baud), 10);
    gtk_widget_set_visible(GTK_WIDGET(ui.custom_baud), FALSE);
    ui.connect = GTK_BUTTON(gtk_button_new());
    tio_ui_connection_label(ui.connect, FALSE);
    gtk_widget_add_css_class(GTK_WIDGET(ui.connect), "suggested-action");
    gtk_widget_add_css_class(GTK_WIDGET(ui.connect), "connect-button");
    ui.status_led = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_valign(ui.status_led, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(ui.status_led, "tio-status-led");
    gtk_accessible_update_state(GTK_ACCESSIBLE(ui.status_led), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
    gtk_widget_add_css_class(GTK_WIDGET(ui.baud), "tio-rate");
    gtk_widget_add_css_class(GTK_WIDGET(ui.custom_baud), "tio-rate");
    GtkWidget *device = tio_ui_row(6), *baud = tio_ui_row(6);
    gtk_widget_set_hexpand(device, TRUE);
    gtk_box_append(GTK_BOX(device), ui.status_led);
    gtk_box_append(GTK_BOX(device), GTK_WIDGET(ui.device_label));
    gtk_box_append(GTK_BOX(device), GTK_WIDGET(ui.device));
    GtkWidget *divider = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_add_css_class(divider, "tio-divider");
    gtk_box_append(GTK_BOX(baud), divider);
    gtk_box_append(GTK_BOX(baud), GTK_WIDGET(ui.baud_label));
    gtk_box_append(GTK_BOX(baud), GTK_WIDGET(ui.baud));
    gtk_box_append(GTK_BOX(baud), GTK_WIDGET(ui.custom_baud));
    tio_adaptive_bar_append(row, device, 90); tio_adaptive_bar_append(row, baud, 30);
    tio_adaptive_bar_append(row, GTK_WIDGET(ui.refresh), 20);
    tio_adaptive_bar_append(row, GTK_WIDGET(ui.connect), 100);
    return ui;
}
static inline TioSendUi tio_send_ui_new(GtkWidget *row, gboolean history)
{
    TioSendUi ui = {0};
    if (history) {
        ui.history = GTK_MENU_BUTTON(gtk_menu_button_new());
        gtk_menu_button_set_icon_name(ui.history, "document-open-recent-symbolic");
        gtk_widget_set_tooltip_text(GTK_WIDGET(ui.history), _("Send history"));
        tio_adaptive_bar_append(row, GTK_WIDGET(ui.history), 10);
    }
    ui.entry = GTK_ENTRY(gtk_entry_new()); gtk_entry_set_placeholder_text(ui.entry, _("Send text…"));
    /* The bar reserves the complete localized placeholder, then gives the
     * editable the remaining width for its horizontally scrolling payload. */
    gtk_editable_set_width_chars(GTK_EDITABLE(ui.entry), 8);
    gtk_widget_set_hexpand(GTK_WIDGET(ui.entry), TRUE); gtk_widget_set_sensitive(GTK_WIDGET(ui.entry), FALSE);
    const char *endings[] = {_("None"), "LF", "CR", "CR+LF", NULL};
    ui.ending = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(endings)); gtk_drop_down_set_selected(ui.ending, 2);
    tio_adaptive_dropdown_configure(ui.ending, FALSE);
    tio_ui_message(GTK_WIDGET(ui.ending), "i18n-choice-0", "None");
    tio_ui_message(GTK_WIDGET(ui.ending), "i18n-tooltip", "Line ending");
    gtk_widget_set_tooltip_text(GTK_WIDGET(ui.ending), _("Line ending"));
    ui.send = GTK_BUTTON(tio_ui_message(gtk_button_new_with_label(_("Send")), "i18n-label", "Send"));
    gtk_widget_set_sensitive(GTK_WIDGET(ui.send), FALSE);
    gtk_widget_add_css_class(GTK_WIDGET(ui.send), "tio-send-button");
    tio_adaptive_bar_append(row, GTK_WIDGET(ui.entry), 90); tio_adaptive_bar_append(row, GTK_WIDGET(ui.ending), 40);
    tio_adaptive_bar_append(row, GTK_WIDGET(ui.send), 100); return ui;
}
static inline TioQuickUi tio_quick_ui_new(GtkWidget *row, gboolean sequences, gboolean analyzer)
{
    TioQuickUi ui = {0};
    for (guint i = 0; i < G_N_ELEMENTS(ui.buttons); i++) {
        ui.buttons[i] = GTK_BUTTON(gtk_button_new_with_label(""));
        tio_ui_wrap_label(GTK_LABEL(gtk_button_get_child(ui.buttons[i])), 16);
        gtk_widget_add_css_class(GTK_WIDGET(ui.buttons[i]), "tio-macro-key");
        gtk_widget_set_sensitive(GTK_WIDGET(ui.buttons[i]), FALSE); gtk_box_append(GTK_BOX(row), GTK_WIDGET(ui.buttons[i]));
    }
    ui.customize = GTK_BUTTON(tio_ui_message(gtk_button_new_with_label(_("Customize…")), "i18n-label", "Customize…"));
    gtk_widget_set_hexpand(GTK_WIDGET(ui.customize), TRUE); gtk_widget_set_halign(GTK_WIDGET(ui.customize), GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(row), GTK_WIDGET(ui.customize));
    if (sequences) { ui.sequences = GTK_BUTTON(gtk_button_new_with_label(_("Sequences…"))); gtk_box_append(GTK_BOX(row), GTK_WIDGET(ui.sequences)); }
    if (analyzer) { ui.analyze = GTK_BUTTON(gtk_button_new_with_label(_("Analyze…"))); gtk_box_append(GTK_BOX(row), GTK_WIDGET(ui.analyze)); }
    ui.hex = GTK_TOGGLE_BUTTON(gtk_toggle_button_new_with_label("HEX"));
    gtk_widget_add_css_class(GTK_WIDGET(ui.hex), "tio-hex-latch");
    gtk_widget_set_tooltip_text(GTK_WIDGET(ui.hex), _("Display incoming bytes as 16-byte hex rows"));
    gtk_box_append(GTK_BOX(row), GTK_WIDGET(ui.hex)); return ui;
}
static inline void tio_search_close_clicked(GtkButton *b, gpointer data)
{ (void)b; gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(data), FALSE); }
static inline TioSearchUi tio_search_ui_new(void)
{
    TioSearchUi ui = {0}; ui.bar = GTK_SEARCH_BAR(gtk_search_bar_new());
    GtkWidget *row = tio_adaptive_bar_new(6), *navigation = tio_ui_row(4);
    gtk_widget_set_hexpand(row, TRUE);
    ui.entry = GTK_SEARCH_ENTRY(gtk_search_entry_new());
    gtk_search_entry_set_placeholder_text(ui.entry, _("Search terminal…"));
    gtk_widget_set_hexpand(GTK_WIDGET(ui.entry), TRUE);
    ui.previous = GTK_BUTTON(gtk_button_new_from_icon_name("go-up-symbolic"));
    ui.next = GTK_BUTTON(gtk_button_new_from_icon_name("go-down-symbolic"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(ui.previous), _("Find previous"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(ui.next), _("Find next"));
    ui.match_case = GTK_TOGGLE_BUTTON(gtk_toggle_button_new_with_label("Aa"));
    ui.regex = GTK_TOGGLE_BUTTON(gtk_toggle_button_new_with_label(".*"));
    tio_ui_message(GTK_WIDGET(ui.match_case), "i18n-tooltip", "Match case");
    gtk_widget_set_tooltip_text(GTK_WIDGET(ui.match_case), _("Match case"));
    tio_ui_message(GTK_WIDGET(ui.regex), "i18n-tooltip", "Regular expression");
    gtk_widget_set_tooltip_text(GTK_WIDGET(ui.regex), _("Regular expression"));
    ui.feedback = GTK_LABEL(gtk_label_new("")); tio_ui_wrap_label(ui.feedback, 28);
    GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_set_tooltip_text(close, _("Close"));
    g_signal_connect(close, "clicked", G_CALLBACK(tio_search_close_clicked), ui.bar);
    GtkWidget *widgets[] = {GTK_WIDGET(ui.previous), GTK_WIDGET(ui.next), GTK_WIDGET(ui.match_case), GTK_WIDGET(ui.regex)};
    for (guint i = 0; i < G_N_ELEMENTS(widgets); i++) gtk_box_append(GTK_BOX(navigation), widgets[i]);
    tio_adaptive_bar_append(row, GTK_WIDGET(ui.entry), 100);
    tio_adaptive_bar_append(row, navigation, 60);
    tio_adaptive_bar_append(row, GTK_WIDGET(ui.feedback), 30);
    tio_adaptive_bar_append(row, close, 95);
    gtk_search_bar_set_child(ui.bar, row); gtk_search_bar_connect_entry(ui.bar, GTK_EDITABLE(ui.entry));
    gtk_search_bar_set_show_close_button(ui.bar, FALSE); return ui;
}
static inline GtkWidget *tio_ui_advanced_scroll(GtkWidget *content)
{
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 300);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), content); return scroll;
}
static inline GtkWidget *tio_ui_console_frame(GtkWidget *content)
{
    GtkWidget *frame = gtk_frame_new(NULL); gtk_widget_add_css_class(frame, "terminal-frame");
    gtk_widget_add_css_class(frame, "tio-terminal-viewport");
    gtk_widget_set_hexpand(frame, TRUE); gtk_widget_set_vexpand(frame, TRUE);
    gtk_frame_set_child(GTK_FRAME(frame), content); return frame;
}
static inline void tio_ui_console_text(GtkTextView *view)
{
    gtk_widget_add_css_class(GTK_WIDGET(view), "highlight-view");
    gtk_text_view_set_editable(view, FALSE); gtk_text_view_set_cursor_visible(view, FALSE);
    gtk_text_view_set_monospace(view, TRUE); gtk_text_view_set_wrap_mode(view, GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(view, 8); gtk_text_view_set_right_margin(view, 8);
    gtk_text_view_set_top_margin(view, 6); gtk_text_view_set_bottom_margin(view, 9);
}

typedef struct { GtkEntry *label, *payload; GtkDropDown *mode, *ending; } TioQuickFieldsUi;
static inline GtkWidget *tio_ui_quick_grid_new(gboolean checksum)
{
    GtkWidget *grid = gtk_grid_new();
    gtk_widget_add_css_class(grid, "tio-card");
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_widget_set_vexpand(grid, TRUE);
    const char *titles[] = {"Button", "Label", "Payload", "Mode", "Line ending", "Checksum"};
    for (guint i = 0; i < (checksum ? 6u : 5u); i++) {
        GtkWidget *label = tio_ui_label(titles[i]); gtk_label_set_xalign(GTK_LABEL(label), 0);
        tio_ui_wrap_label(GTK_LABEL(label), 14);
        gtk_widget_add_css_class(label, "tio-section-title");
        gtk_grid_attach(GTK_GRID(grid), label, (gint)i, 0, 1, 1);
    }
    return grid;
}
static inline TioQuickFieldsUi tio_ui_quick_fields_new(GtkGrid *grid, guint index, const char *label,
    const char *payload, guint mode, guint ending)
{
    TioQuickFieldsUi ui = {0};
    g_return_val_if_fail(index < 4, ui);
    g_autofree gchar *number = g_strdup_printf("%u", index + 1);
    GtkWidget *number_label = gtk_label_new(number); gtk_label_set_xalign(GTK_LABEL(number_label), 0);
    ui.label = GTK_ENTRY(gtk_entry_new()); gtk_editable_set_text(GTK_EDITABLE(ui.label), label);
    ui.payload = GTK_ENTRY(gtk_entry_new()); gtk_editable_set_text(GTK_EDITABLE(ui.payload), payload);
    gtk_editable_set_width_chars(GTK_EDITABLE(ui.label), 10);
    gtk_editable_set_width_chars(GTK_EDITABLE(ui.payload), 16);
    gtk_widget_set_hexpand(GTK_WIDGET(ui.payload), TRUE);
    const char *modes[] = {_("Text"), "HEX", NULL}, *endings[] = {_("None"), "LF", "CR", "CR+LF", NULL};
    ui.mode = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(modes)); ui.ending = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(endings));
    tio_adaptive_dropdown_configure(ui.mode, FALSE); tio_adaptive_dropdown_configure(ui.ending, FALSE);
    gtk_drop_down_set_selected(ui.mode, MIN(mode, 1)); gtk_drop_down_set_selected(ui.ending, MIN(ending, 3));
    GtkWidget *widgets[] = {number_label, GTK_WIDGET(ui.label), GTK_WIDGET(ui.payload), GTK_WIDGET(ui.mode), GTK_WIDGET(ui.ending)};
    for (guint i = 0; i < G_N_ELEMENTS(widgets); i++) gtk_grid_attach(grid, widgets[i], (gint)i, (gint)index * 3 + 1, 1, 1);
    return ui;
}

typedef struct {
    GtkWidget *root;
    GtkLabel *title, *appearance, *theme_label, *language_label;
    GtkDropDown *theme, *language;
} TioAppearanceUi;
static inline TioAppearanceUi tio_appearance_ui_new(const char *const *languages, guint language, guint theme)
{
    TioAppearanceUi ui = {0}; ui.root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_size_request(ui.root, 360, -1); tio_ui_margins(ui.root, 16);
    ui.title = GTK_LABEL(tio_ui_label("Settings")); gtk_label_set_xalign(ui.title, 0);
    gtk_widget_add_css_class(GTK_WIDGET(ui.title), "settings-title");
    ui.appearance = GTK_LABEL(tio_ui_label("Appearance")); gtk_label_set_xalign(ui.appearance, 0);
    gtk_widget_add_css_class(GTK_WIDGET(ui.appearance), "settings-section-title");
    gtk_box_append(GTK_BOX(ui.root), GTK_WIDGET(ui.title)); gtk_box_append(GTK_BOX(ui.root), GTK_WIDGET(ui.appearance));
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10); gtk_widget_add_css_class(card, "settings-card");
    const char *themes[] = {_("Follow system"), _("Light"), _("Dark"), NULL};
    ui.theme = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(themes));
    tio_ui_message(GTK_WIDGET(ui.theme), "i18n-choice-0", "Follow system"); gtk_drop_down_set_selected(ui.theme, theme);
    ui.language = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(languages)); gtk_drop_down_set_selected(ui.language, language);
    tio_adaptive_dropdown_configure(ui.theme, FALSE); tio_adaptive_dropdown_configure(ui.language, FALSE);
    ui.theme_label = GTK_LABEL(tio_ui_label("Theme")); ui.language_label = GTK_LABEL(tio_ui_label("Language"));
    GtkLabel *labels[] = {ui.theme_label, ui.language_label}; GtkDropDown *choices[] = {ui.theme, ui.language};
    for (guint i = 0; i < 2; i++) {
        GtkWidget *row = tio_ui_wrap_row(8);
        gtk_label_set_xalign(labels[i], 0); gtk_widget_set_hexpand(GTK_WIDGET(labels[i]), TRUE);
        gtk_box_append(GTK_BOX(row), GTK_WIDGET(labels[i])); gtk_box_append(GTK_BOX(row), GTK_WIDGET(choices[i]));
        gtk_box_append(GTK_BOX(card), row);
    }
    gtk_box_append(GTK_BOX(ui.root), card); return ui;
}

static inline void tio_ui_set_connected_visual(GtkButton *connect, GtkWidget *led, gboolean connected)
{
    if (connect) {
        if (connected) gtk_widget_add_css_class(GTK_WIDGET(connect), "is-connected");
        else gtk_widget_remove_css_class(GTK_WIDGET(connect), "is-connected");
    }
    if (led) {
        gtk_widget_remove_css_class(led, "is-reconnecting");
        if (connected) gtk_widget_add_css_class(led, "is-live");
        else gtk_widget_remove_css_class(led, "is-live");
    }
}
static inline void tio_workspace_install_css(void) { tio_retro_install_css(); }
