/* SPDX-License-Identifier: GPL-3.0-only */
#include "log_rotation_controls.h"
#include <glib/gi18n.h>
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#else
#include "ui_language.h"
#endif
#include "workspace_ui.h"

typedef struct {
    TioSessionConfig *config;
    GtkDropDown *size, *time;
    GtkSpinButton *keep;
    gboolean syncing;
} Controls;
static GtkWidget *source_label(const char *id)
{
    GtkWidget *label = gtk_label_new(_(id)); tio_ui_message(label, "i18n-label", id); return label;
}
static const guint sizes[] = {0, 1, 5, 10, 50};
static const guint times[] = {0, 3600, 86400};
static void changed(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)object; (void)spec; Controls *controls = g_object_get_data(G_OBJECT(data), "log-rotation-policy");
    if (!controls || !controls->config || controls->syncing) return;
    controls->config->log_rotate_mb = sizes[MIN(gtk_drop_down_get_selected(controls->size), 4)];
    controls->config->log_rotate_seconds = times[MIN(gtk_drop_down_get_selected(controls->time), 2)];
    controls->config->log_keep_files = gtk_spin_button_get_value_as_int(controls->keep);
}
static void keep_changed(GtkSpinButton *spin, gpointer data) { changed(G_OBJECT(spin), NULL, data); }
void tio_log_rotation_controls_sync(GtkWidget *widget)
{
    if (!widget) return;
    Controls *controls = g_object_get_data(G_OBJECT(widget), "log-rotation-policy");
    if (!controls || !controls->config) return;
    controls->syncing = TRUE;
    guint size = 0, time = 0;
    for (guint i = 0; i < G_N_ELEMENTS(sizes); i++) if (sizes[i] == controls->config->log_rotate_mb) size = i;
    for (guint i = 0; i < G_N_ELEMENTS(times); i++) if (times[i] == controls->config->log_rotate_seconds) time = i;
    gtk_drop_down_set_selected(controls->size, size); gtk_drop_down_set_selected(controls->time, time);
    gtk_spin_button_set_value(controls->keep, controls->config->log_keep_files);
    controls->syncing = FALSE;
}
GtkWidget *tio_log_rotation_controls(TioSessionConfig *config)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *row = tio_ui_wrap_row(8); gtk_box_append(GTK_BOX(box), row);
    Controls *controls = g_new0(Controls, 1); controls->config = config;
    const char *size_items[] = {_("Off"), "1 MiB", "5 MiB", "10 MiB", "50 MiB", NULL};
    const char *time_items[] = {_("Off"), _("Hourly"), _("Daily"), NULL};
    controls->size = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(size_items));
    controls->time = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(time_items));
    controls->keep = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(0, 1000, 1));
    gtk_widget_set_name(box, "log-rotation-controls");
    gtk_widget_set_name(GTK_WIDGET(controls->size), "log-rotation-size");
    gtk_widget_set_name(GTK_WIDGET(controls->time), "log-rotation-time");
    gtk_widget_set_name(GTK_WIDGET(controls->keep), "log-rotation-keep");
    tio_ui_message(GTK_WIDGET(controls->size), "i18n-choice-0", "Off");
    tio_ui_message(GTK_WIDGET(controls->time), "i18n-choice-0", "Off");
    tio_ui_message(GTK_WIDGET(controls->time), "i18n-choice-1", "Hourly");
    tio_ui_message(GTK_WIDGET(controls->time), "i18n-choice-2", "Daily");
    tio_ui_control_pair(row, source_label(N_("Rotate log at")), GTK_WIDGET(controls->size));
    tio_ui_control_pair(row, source_label(N_("Rotate log every")), GTK_WIDGET(controls->time));
    tio_ui_control_pair(row, source_label(N_("Keep log files (0=all)")), GTK_WIDGET(controls->keep));
    gtk_accessible_update_property(GTK_ACCESSIBLE(controls->size), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Rotate log at"), -1);
    gtk_accessible_update_property(GTK_ACCESSIBLE(controls->time), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Rotate log every"), -1);
    gtk_accessible_update_property(GTK_ACCESSIBLE(controls->keep), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Keep log files (0=all)"), -1);
    GtkWidget *hint = source_label(N_("Rotation creates dated sibling files on the next connection. Retention removes only files from that recording. Existing files are kept."));
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE); gtk_label_set_xalign(GTK_LABEL(hint), 0);
    gtk_widget_add_css_class(hint, "settings-hint"); gtk_box_append(GTK_BOX(box), hint);
    g_object_set_data_full(G_OBJECT(box), "log-rotation-policy", controls, g_free);
    tio_log_rotation_controls_sync(box);
    g_signal_connect_object(controls->size, "notify::selected", G_CALLBACK(changed), box, 0);
    g_signal_connect_object(controls->time, "notify::selected", G_CALLBACK(changed), box, 0);
    g_signal_connect_object(controls->keep, "value-changed", G_CALLBACK(keep_changed), box, 0);
    return box;
}

void tio_log_rotation_controls_shutdown(GtkWidget *widget)
{
    if (!widget) return;
    Controls *controls = g_object_get_data(G_OBJECT(widget), "log-rotation-policy");
    if (controls) controls->config = NULL;
    gtk_widget_set_sensitive(widget, FALSE);
}
