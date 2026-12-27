/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_console_private.h"
#include "serial_tools.h"
#include "native_instrument.h"
#include "transfer_controls.h"
#include "log_rotation_controls.h"

static GtkSpinButton *tool_spin(GtkWidget *box, const char *label, guint maximum, guint value)
{
    GtkSpinButton *spin = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(0, maximum, 1));
    gtk_spin_button_set_value(spin, value);
    tio_ui_control_pair(box, gtk_label_new(label), GTK_WIDGET(spin)); return spin;
}
static GtkDropDown *tool_dropdown(GtkWidget *box, const char *label, const char *const *items, guint selected)
{
    GtkDropDown *dropdown = tio_native_console_dropdown(NULL, NULL, items, selected);
    tio_ui_control_pair(box, label ? gtk_label_new(label) : NULL, GTK_WIDGET(dropdown));
    return dropdown;
}
static GtkWidget *tool_section(Tab *tab, const char *title)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8); gtk_widget_add_css_class(box, "settings-card");
    gtk_stack_add_titled(tab->settings_stack, box, NULL, title); return box;
}
void tio_native_console_tools_snapshot(Tab *tab)
{
    if (!tab->timestamp_format) return;
    const char *formats[] = {"24hour", "24hour-start", "24hour-delta", "iso8601", "epoch"};
    tab->config.auto_connect = tio_native_console_choice(tab->auto_connect); tio_native_console_replace(&tab->config.exclude_devices, tio_native_console_entry(tab->exclude_devices));
    tab->config.connection_notify = tio_native_console_checked(tab->connection_notify); tab->config.connection_sound = tio_native_console_checked(tab->connection_sound);
    tab->config.timestamps = tio_native_console_checked(tab->timestamps);
    tio_native_console_replace(&tab->config.timestamp_format, formats[MIN(tio_native_console_choice(tab->timestamp_format), 4)]);
    tab->config.log_append = tio_native_console_checked(tab->log_append); tab->config.log_strip = tio_native_console_checked(tab->log_strip);
    tab->config.dtr_default = tio_native_console_choice(tab->dtr_default); tab->config.rts_default = tio_native_console_choice(tab->rts_default);
    tab->config.line_pulse_ms = gtk_spin_button_get_value_as_int(tab->pulse_ms);
    tab->config.output_delay = gtk_spin_button_get_value_as_int(tab->byte_delay);
    tab->config.output_line_delay = gtk_spin_button_get_value_as_int(tab->line_delay);
    tab->config.capture_part_mb = gtk_spin_button_get_value_as_int(tab->capture_part_spin);
    tab->config.capture_part_seconds = gtk_spin_button_get_value_as_int(tab->capture_time_spin);
    tab->config.capture_keep_files = gtk_spin_button_get_value_as_int(tab->capture_keep_spin);
    tab->config.capture_disk_mb = gtk_spin_button_get_value_as_int(tab->capture_disk_spin);
}
GtkWidget *tio_native_console_tool_hint(GtkWidget *box, const char *message)
{
    GtkWidget *hint = gtk_label_new(message); tio_ui_wrap_label(GTK_LABEL(hint), 90); gtk_label_set_xalign(GTK_LABEL(hint), 0);
    gtk_widget_add_css_class(hint, "settings-hint"); tio_native_console_append(box, hint); return hint;
}
void tio_native_console_tools_controls(Tab *tab)
{
    /* Same order and grouping as the Linux session panel. */
    GtkWidget *box = tool_section(tab, _("Session")), *r = tio_ui_wrap_row(8); tio_native_console_append(box, r);
    const char *formats[] = {_("Time"), _("Time since start"), _("Time since previous line"), "ISO 8601", "Epoch", NULL};
    const char *ids[] = {"24hour", "24hour-start", "24hour-delta", "iso8601", "epoch"}; guint selected = 0;
    for (guint i = 0; i < 5; i++) if (!g_strcmp0(ids[i], tab->config.timestamp_format)) selected = i;
    tio_native_console_append(r, gtk_label_new(_("Timestamp format")));
    tab->timestamp_format = tio_native_console_dropdown(r, NULL, formats, selected);
    tio_ui_message(GTK_WIDGET(tab->timestamp_format), "i18n-choice-1", "Time since start");
    tio_ui_message(GTK_WIDGET(tab->timestamp_format), "i18n-choice-2", "Time since previous line");
    r = tio_ui_wrap_row(8); tio_native_console_append(box, r);
    tab->byte_delay = tool_spin(r, _("Character delay (ms)"), 60000, tab->config.output_delay);
    tab->line_delay = tool_spin(r, _("Line delay (ms)"), 60000, tab->config.output_line_delay);
    r = tio_ui_wrap_row(8); tio_native_console_append(box, r);
    tab->log_append = tio_native_console_check(r, _("Append log"), tab->config.log_append);
    tab->log_strip = tio_native_console_check(r, _("Strip ANSI escapes in log"), tab->config.log_strip);
    box = tool_section(tab, _("Serial lines")); r = tio_ui_wrap_row(8); tio_native_console_append(box, r);
    const char *defaults[] = {_("Unchanged"), _("Low"), _("High"), NULL};
    tab->dtr_default = tool_dropdown(r, _("DTR on connect"), defaults, tab->config.dtr_default);
    tab->rts_default = tool_dropdown(r, _("RTS on connect"), defaults, tab->config.rts_default);
    tab->pulse_ms = tool_spin(r, _("Pulse (ms)"), 10000, tab->config.line_pulse_ms);
    gtk_spin_button_set_range(tab->pulse_ms, 1, 10000);
    r = tio_ui_wrap_row(8); tio_native_console_append(box, r);
    /* line_clicked decodes action / 2 as the line (DTR, RTS, Break) and action % 2 as the level. */
    const char *names[] = {"Send Break", "DTR Low", "DTR High", "DTR Pulse", "RTS Low", "RTS High", "RTS Pulse"};
    const gint actions[] = {4, 0, 1, -1, 2, 3, -2};
    for (guint i = 0; i < G_N_ELEMENTS(actions); i++) {
        GtkWidget *b;
        if (actions[i] >= 0) {
            b = tio_native_console_button(r, _(names[i]), G_CALLBACK(native_instrument_line_clicked), tab); g_object_set_data(G_OBJECT(b), "line", GINT_TO_POINTER(actions[i]));
        } else {
            b = tio_native_console_button(r, _(names[i]), G_CALLBACK(native_instrument_pulse_clicked), tab);
            g_object_set_data(G_OBJECT(b), "pulse-line", GUINT_TO_POINTER(actions[i] == -2));
        }
        native_instrument_register_line(tab, b, actions[i] >= 0 ? (guint)actions[i] / 2 : actions[i] == -2 ? 1u : 0u);
    }
    tio_native_console_tool_hint(box, _("Defaults and output delays apply on the next connection. RS-485 automatic direction requires an adapter with hardware auto-direction on macOS."));
    box = tool_section(tab, _("Reconnect")); r = tio_ui_wrap_row(8); tio_native_console_append(box, r);
    tio_native_console_append(r, GTK_WIDGET(tab->reconnect));
    const char *strategies[] = {_("Same device"), _("Next new device"), _("Latest device"), NULL};
    tab->auto_connect = tool_dropdown(r, NULL, strategies, MIN(tab->config.auto_connect, 2));
    r = tio_ui_wrap_row(8); tio_native_console_append(box, r); tab->exclude_devices = tio_native_console_field(r, "Exclude devices (regex)", tab->config.exclude_devices, 24);
    gtk_widget_set_hexpand(GTK_WIDGET(tab->exclude_devices), TRUE);
    r = tio_ui_wrap_row(8); tio_native_console_append(box, r); tab->connection_notify = tio_native_console_check(r, _("Desktop notifications"), tab->config.connection_notify);
    tab->connection_sound = tio_native_console_check(r, _("Connection sound"), tab->config.connection_sound);
    tio_native_console_tool_hint(box, _("USB adapters with a unique serial number reconnect by identity. Others retry the same path. New/latest selects a device when Connect is pressed."));
    tio_native_console_button(tab->settings_actions, _("Modbus RTU…"), G_CALLBACK(tio_native_console_modbus_rtu), tab);
    box = tool_section(tab, _("File transfer")); r = tio_ui_wrap_row(8); tio_native_console_append(box, r);
    tab->transfer_protocol = tool_dropdown(r, _("Protocol"), tio_transfer_protocols, 0);
    tab->transfer_timeout = tool_spin(r, _("Timeout (s)"), 86400, 120);
    gtk_spin_button_set_range(tab->transfer_timeout, 1, 86400);
    tio_native_console_append(box, tio_transfer_size_control(tab->transfer_protocol, &tab->transfer_receive_size));
    r = tio_ui_wrap_row(8); tio_native_console_append(box, r); tio_native_console_button(r, _("Send file…"), G_CALLBACK(tio_native_console_transfer_choose), tab);
    GtkWidget *b = tio_native_console_button(r, _("Receive into folder…"), G_CALLBACK(tio_native_console_transfer_choose), tab); g_object_set_data(G_OBJECT(b), "receive", GINT_TO_POINTER(1));
    tio_native_console_button(r, _("Cancel transfer"), G_CALLBACK(tio_native_console_transfer_cancel), tab);
    tab->transfer_status = GTK_LABEL(tio_native_console_tool_hint(box, _("Choose an empty receive directory to protect existing files")));
    box = tool_section(tab, _("Recording"));
    GtkWidget *rotation = tio_log_rotation_controls(&tab->config);
    g_object_set_data(G_OBJECT(tab->page), "log-rotation-controls", rotation);
    tio_native_console_append(box, rotation);
    r = tio_ui_wrap_row(8); tio_native_console_append(box, r);
    tab->capture_part_spin = tool_spin(r, _("Part MiB"), 128, MAX(1, tab->config.capture_part_mb));
    gtk_spin_button_set_range(tab->capture_part_spin, 1, 128);
    tab->capture_time_spin = tool_spin(r, _("Part seconds (0=off)"), 86400, tab->config.capture_part_seconds);
    r = tio_ui_wrap_row(8); tio_native_console_append(box, r);
    tab->capture_keep_spin = tool_spin(r, _("Keep parts"), 1000, MAX(1, tab->config.capture_keep_files));
    gtk_spin_button_set_range(tab->capture_keep_spin, 1, 1000);
    tab->capture_disk_spin = tool_spin(r, _("Disk MiB"), 1048576, MAX(1, tab->config.capture_disk_mb));
    gtk_spin_button_set_range(tab->capture_disk_spin, 1, 1048576);
    r = tio_ui_wrap_row(8); tio_native_console_append(box, r);
    tab->capture_button = GTK_BUTTON(tio_native_console_button(r, _("Start recording…"), G_CALLBACK(tio_native_console_on_capture_clicked), tab));
    tab->capture_label = GTK_LABEL(tio_native_console_tool_hint(box, ""));
}
