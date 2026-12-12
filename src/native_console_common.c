/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_parity_ui.h"
#include "native_console_private.h"
#include "serial_tools.h"

void tio_native_console_set_status(Tab *tab, const char *text) { tio_ui_set_label_if_changed(tab->status, text); }
const char *tio_native_console_entry(GtkEntry *e) { return gtk_editable_get_text(GTK_EDITABLE(e)); }
void tio_native_console_text(GtkEntry *e, const char *value) { gtk_editable_set_text(GTK_EDITABLE(e), value ? value : ""); }
guint tio_native_console_choice(GtkDropDown *d) { return gtk_drop_down_get_selected(d); }
gboolean tio_native_console_checked(GtkCheckButton *b) { return gtk_check_button_get_active(b); }
void tio_native_console_replace(gchar **destination, const char *value) { g_free(*destination); *destination = g_strdup(value ? value : ""); }
void tio_native_console_append(GtkWidget *box, GtkWidget *widget) { if (box) gtk_box_append(GTK_BOX(box), widget); }
GtkWidget *tio_native_console_row(void) { return tio_ui_row(8); }
GtkWidget *tio_native_console_button(GtkWidget *box, const char *label, GCallback callback, gpointer data)
{
    GtkWidget *b = label ? gtk_button_new_with_label(label) : gtk_button_new(); tio_native_console_append(box, b);
    g_signal_connect(b, "clicked", callback, data); return b;
}
GtkEntry *tio_native_console_field(GtkWidget *box, const char *label, const char *value, int width)
{
    if (label) tio_native_console_append(box, tio_ui_label(label));
    GtkEntry *e = GTK_ENTRY(gtk_entry_new()); tio_native_console_text(e, value);
    gtk_editable_set_width_chars(GTK_EDITABLE(e), MIN(width, 12));
    gtk_editable_set_max_width_chars(GTK_EDITABLE(e), width);
    gtk_widget_set_hexpand(GTK_WIDGET(e), TRUE); tio_native_console_append(box, GTK_WIDGET(e)); return e;
}
GtkCheckButton *tio_native_console_check(GtkWidget *box, const char *label, gboolean active)
{
    GtkCheckButton *b = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(label));
    for (GtkWidget *child = gtk_widget_get_first_child(GTK_WIDGET(b)); child;
         child = gtk_widget_get_next_sibling(child)) {
        if (GTK_IS_LABEL(child)) tio_ui_wrap_label(GTK_LABEL(child), 32);
    }
    gtk_check_button_set_active(b, active); tio_native_console_append(box, GTK_WIDGET(b)); return b;
}
GtkDropDown *tio_native_console_dropdown(GtkWidget *box, const char *label, const char *const *items, guint selected)
{
    if (label) tio_native_console_append(box, gtk_label_new(label));
    GtkDropDown *d = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(items));
    tio_adaptive_dropdown_configure(d, FALSE);
    gtk_drop_down_set_selected(d, selected); tio_native_console_append(box, GTK_WIDGET(d)); return d;
}
/* A right-aligned caption and its full-width control inside a settings grid. */
void tio_native_console_grid_row(GtkWidget *grid, int top, const char *caption, GtkWidget *widget)
{
    GtkWidget *label = gtk_label_new(caption); gtk_label_set_xalign(GTK_LABEL(label), 1); gtk_widget_add_css_class(label, "dim-label");
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 12);
    gtk_grid_attach(GTK_GRID(grid), label, 0, top, 1, 1);
    gtk_widget_set_hexpand(widget, TRUE); gtk_grid_attach(GTK_GRID(grid), widget, 1, top, 1, 1);
}
void tio_native_console_snapshot(Tab *tab)
{
    TioSessionConfig *c = &tab->config;
    if (g_strcmp0(c->device, tio_native_console_entry(tab->device))) {
        g_autofree gchar *identity = tio_native_device_identity(tio_native_console_entry(tab->device)); tio_native_console_replace(&c->device_id, identity);
    }
    tio_native_console_replace(&c->device, tio_native_console_entry(tab->device)); tio_native_console_replace(&c->baud, tio_native_console_entry(tab->baud));
    const char *bits[] = {"5", "6", "7", "8"}, *stops[] = {"1", "2"};
    const char *flow[] = {"none", "hard", "soft"};
    const char *endings[] = {"none", "lf", "cr", "crlf"};
    tio_native_console_replace(&c->data_bits, bits[MIN(tio_native_console_choice(tab->bits), 3)]);
    tio_native_console_replace(&c->stop_bits, stops[MIN(tio_native_console_choice(tab->stops), 1)]);
    tio_native_console_replace(&c->parity, tio_serial_parity_value(tio_native_console_choice(tab->parity)));
    tio_native_console_replace(&c->flow, flow[MIN(tio_native_console_choice(tab->flow), 2)]);
    tio_native_console_replace(&c->line_ending, endings[MIN(tio_native_console_choice(tab->ending), 3)]);
    tio_native_console_replace(&c->log_file, tio_native_console_entry(tab->log_path));
    c->local_echo = tio_native_console_checked(tab->echo); c->hex_output = gtk_toggle_button_get_active(tab->hex_rx);
    c->reconnect = tio_native_console_checked(tab->reconnect); c->logging = tio_native_console_checked(tab->logging);
    tio_native_console_tools_snapshot(tab);
}
void tio_native_console_snapshot_settings(App *app)
{
    app->settings.native_tools_version = 1;
    if (app->restore_tabs) app->settings.restore_tabs = tio_native_console_checked(app->restore_tabs);
    tio_settings_clear_tabs(&app->settings);
    for (guint i = 0; i < app->tabs->len; i++) {
        Tab *tab = g_ptr_array_index(app->tabs, i); tio_native_console_snapshot(tab);
        tio_settings_add_tab(&app->settings, &tab->config);
    }
}
gboolean tio_native_console_ensure_settings_directory(App *app, GError **error)
{
    g_autofree gchar *directory = g_path_get_dirname(app->settings_path);
    if (g_mkdir_with_parents(directory, 0700) < 0) {
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno)); return FALSE;
    }
    return TRUE;
}
gboolean tio_native_console_save(App *app, GError **error)
{
    tio_native_console_snapshot_settings(app);
    return tio_native_console_ensure_settings_directory(app, error)
        && tio_settings_save_to_store(&app->settings, app->settings_path, error);
}
