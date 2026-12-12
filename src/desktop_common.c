/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"
#include "desktop_display.h"
#include "serial_composer.h"

/* Dialogs may finish after their session has closed or moved. */
TabRequest *tab_request_new(TioTab *tab, const char *text)
{
    TabRequest *request = g_new0(TabRequest, 1);
    g_weak_ref_init(&request->window, tab->app->window);
    request->id = tab->id; request->text = g_strdup(text);
    return request;
}
void tab_request_free(TabRequest *request)
{
    g_weak_ref_clear(&request->window); g_free(request->text); g_free(request);
}
TioTab *tab_request_resolve(TabRequest *request, GtkWindow *window)
{
    if (!window || !gtk_widget_get_visible(GTK_WIDGET(window))) return NULL;
    TioApp *app = g_object_get_data(G_OBJECT(window), "tio-gui");
    if (!app) return NULL;
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *tab = g_ptr_array_index(app->tabs, i);
        if (tab->id == request->id && !tab->close_requested) return tab;
    }
    return NULL;
}

void focus_log_view(TioTab *tab)
{
    GtkTextView *view = desktop_display_active_view(tab);
    gtk_widget_grab_focus(view ? GTK_WIDGET(view) : GTK_WIDGET(tab->terminal));
}

const char *const language_values[8] = {"system", "zh_CN", "zh_TW", "en", "ja", "de", "ko", NULL};
const char *const theme_values[4] = {"system", "light", "dark", NULL};
const char *const timestamp_format_values[6] = {
    "24hour", "24hour-start", "24hour-delta", "iso8601", "epoch", NULL,
};
const char *const log_filename_templates[4] = {
    "tio-gui-{device}-{date}-{time}.log",
    "{date}-{time}-{device}.log",
    "{device}-{date}-{time}.log",
    NULL,
};
const char *const line_ending_values[5] = {"none", "lf", "cr", "crlf", NULL};

const char *line_ending_bytes(const char *line_ending)
{
    if (g_strcmp0(line_ending, "lf") == 0) {
        return "\n";
    }
    if (g_strcmp0(line_ending, "crlf") == 0) {
        return "\r\n";
    }
    if (g_strcmp0(line_ending, "cr") == 0) {
        return "\r";
    }
    return "";
}

guint value_index(const char *const *values, const char *wanted, guint fallback)
{
    for (guint index = 0; values[index] != NULL; ++index) {
        if (g_strcmp0(values[index], wanted) == 0) {
            return index;
        }
    }
    return fallback;
}

void set_status(TioTab *tab, const char *message)
{
    tio_ui_set_label_if_changed(tab->status_label, message);
    tio_composer_refresh(tab->content);
}

GtkWidget *make_label(const char *text)
{
    GtkWidget *label = gtk_label_new(text);
    tio_ui_wrap_label(GTK_LABEL(label), 40);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    return label;
}

GtkDropDown *make_string_dropdown(const char *const *values, guint selected)
{
    GtkStringList *model = gtk_string_list_new(values);
    GtkDropDown *dropdown = GTK_DROP_DOWN(gtk_drop_down_new(G_LIST_MODEL(model), NULL));
    tio_adaptive_dropdown_configure(dropdown, FALSE);
    gtk_drop_down_set_selected(dropdown, selected);
    return dropdown;
}

GtkSpinButton *make_spin_button(guint value, double maximum, double step)
{
    GtkSpinButton *spin = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(0.0, maximum, step));
    gtk_spin_button_set_value(spin, value);
    gtk_editable_set_width_chars(GTK_EDITABLE(spin), 6);
    return spin;
}

/* Keep each labelled control together; move groups to the next line at their
   natural widths instead of squeezing the translated captions. */
GtkWidget *make_settings_row(GtkWidget *parent)
{
    GtkWidget *row = tio_ui_wrap_row(8);
    gtk_box_append(GTK_BOX(parent), row);
    return row;
}

void append_labelled(GtkWidget *row, GtkLabel *label, GtkWidget *control)
{
    tio_ui_control_pair(row, GTK_WIDGET(label), control);
}
