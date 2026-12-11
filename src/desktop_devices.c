/* SPDX-License-Identifier: GPL-3.0-only */
#define _XOPEN_SOURCE 700
#include <stdlib.h>
#include "desktop_internal.h"
#include <glob.h>

static const char *const all_device_patterns[2] = {
    "/dev/tty*",
    NULL,
};

static const char *const common_device_patterns[3] = {
    "/dev/ttyUSB*",
    "/dev/ttyACM*",
    NULL,
};

static guint device_priority(const char *path)
{
    if (g_str_has_prefix(path, "/dev/ttyACM")) {
        return 0;
    }
    if (g_str_has_prefix(path, "/dev/ttyUSB")) {
        return 1;
    }
    return 2;
}

static gint compare_devices(gconstpointer left, gconstpointer right)
{
    const char *const *left_string = left;
    const char *const *right_string = right;
    guint left_priority = device_priority(*left_string);
    guint right_priority = device_priority(*right_string);
    if (left_priority != right_priority) {
        return left_priority < right_priority ? -1 : 1;
    }

    g_autofree gchar *left_key = g_utf8_collate_key_for_filename(*left_string, -1);
    g_autofree gchar *right_key = g_utf8_collate_key_for_filename(*right_string, -1);
    return strcmp(left_key, right_key);
}

/* /dev/ttyUSB numbering moves around between reboots and re-plugs, so profiles
   remember the by-id name whenever udev created one. */
gchar *device_stable_id(const char *device)
{
    if (device == NULL || device[0] == '\0') {
        return NULL;
    }

    g_autofree gchar *target = realpath(device, NULL);
    if (target == NULL) {
        return NULL;
    }

    g_autoptr(GDir) directory = g_dir_open("/dev/serial/by-id", 0, NULL);
    if (directory == NULL) {
        return NULL;
    }

    const char *name = NULL;
    while ((name = g_dir_read_name(directory)) != NULL) {
        g_autofree gchar *link = g_build_filename("/dev/serial/by-id", name, NULL);
        g_autofree gchar *resolved = realpath(link, NULL);
        if (g_strcmp0(resolved, target) == 0) {
            return g_steal_pointer(&link);
        }
    }
    return NULL;
}

gchar *device_from_stable_id(const char *device_id)
{
    if (device_id == NULL || device_id[0] == '\0') {
        return NULL;
    }
    return realpath(device_id, NULL);
}

/* A serial device belongs to one session at a time: tio takes a lock, so a
   second session on the same port fails with a message the user has to decode.
   Answer the question here instead. Uses the config captured at connect time,
   which is what the running tio was actually given. */
TioTab *tab_holding_device(TioApp *app, const char *device, const TioTab *except)
{
    if (device == NULL || device[0] == '\0') {
        return NULL;
    }
    for (guint index = 0; index < app->tabs->len; ++index) {
        TioTab *other = g_ptr_array_index(app->tabs, index);
        if (other == except || other->child_pid <= 0) {
            continue;
        }
        if (g_strcmp0(other->config.device, device) == 0) {
            return other;
        }
    }
    return NULL;
}

gboolean log_path_in_use(TioApp *app, const char *path, const TioTab *except)
{
    for (guint index = 0; index < app->tabs->len; ++index) {
        TioTab *other = g_ptr_array_index(app->tabs, index);
        if (other != except && g_strcmp0(other->log_path, path) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

void on_device_item_setup(GtkSignalListItemFactory *factory,
                                 GObject *item,
                                 gpointer user_data)
{
    (void)factory;
    (void)user_data;
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0F);
    tio_ui_wrap_label(GTK_LABEL(label), 48);
    gtk_list_item_set_child(GTK_LIST_ITEM(item), label);
}

/* Marks the devices other sessions are holding. The row stays selectable:
   GtkDropDown has no per-item sensitivity, and connect_tio refuses anyway. */
void on_device_item_bind(GtkSignalListItemFactory *factory,
                                GObject *item,
                                gpointer user_data)
{
    (void)factory;
    TioTab *tab = user_data;
    GtkStringObject *entry = gtk_list_item_get_item(GTK_LIST_ITEM(item));
    GtkWidget *label = gtk_list_item_get_child(GTK_LIST_ITEM(item));
    if (entry == NULL || label == NULL) {
        return;
    }
    const char *device = gtk_string_object_get_string(entry);
    gtk_widget_set_tooltip_text(label, device);
    if (gtk_drop_down_get_selected(tab->auto_connect_dropdown) == 0 &&
        tab_holding_device(tab->app, device, tab) != NULL) {
        g_autofree gchar *text = g_strdup_printf(_("%s · in use"), device);
        gtk_label_set_text(GTK_LABEL(label), text);
        gtk_widget_add_css_class(label, "dim-label");
    } else {
        gtk_label_set_text(GTK_LABEL(label), device);
        gtk_widget_remove_css_class(label, "dim-label");
    }
}

void refresh_devices(TioTab *tab)
{
    g_autofree gchar *wanted = g_strdup(selected_string(tab->device_dropdown));
    if (!wanted || !*wanted) { g_free(wanted); wanted = g_strdup(tab->config.device); }
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GPtrArray *devices = g_ptr_array_new_with_free_func(g_free);

    const char *const *patterns =
        gtk_check_button_get_active(tab->app->show_all_ttys_check)
            ? all_device_patterns
            : common_device_patterns;

    for (size_t pattern_index = 0; patterns[pattern_index] != NULL; ++pattern_index) {
        glob_t matches = {0};
        if (glob(patterns[pattern_index], GLOB_NOSORT, NULL, &matches) == 0) {
            for (size_t match_index = 0; match_index < matches.gl_pathc; ++match_index) {
                const char *path = matches.gl_pathv[match_index];
                if (!g_hash_table_contains(seen, path)) {
                    g_hash_table_add(seen, g_strdup(path));
                    g_ptr_array_add(devices, g_strdup(path));
                }
            }
        }
        globfree(&matches);
    }

    guint detected = devices->len;
    if (wanted && *wanted && !g_hash_table_contains(seen, wanted))
        g_ptr_array_add(devices, g_strdup(wanted));
    g_ptr_array_sort(devices, compare_devices);

    GtkStringList *model = gtk_string_list_new(NULL);
    guint selected = GTK_INVALID_LIST_POSITION;
    for (guint index = 0; index < devices->len; ++index) {
        const char *item = g_ptr_array_index(devices, index);
        gtk_string_list_append(model, item);
        if (g_strcmp0(item, wanted) == 0) selected = index;
    }
    if (devices->len > 0 && selected == GTK_INVALID_LIST_POSITION) selected = 0;
    tio_ui_sync_string_dropdown(tab->device_dropdown, model, selected);
    g_object_unref(model);

    if (devices->len > 0) {
        const char *format = ui_ntranslate("Found %u serial device",
                                     "Found %u serial devices",
                                     devices->len);
        g_autofree gchar *message = g_strdup_printf(format, detected);
        set_status(tab, message);
    } else {
        set_status(tab, _("No serial devices found"));
    }

    g_ptr_array_unref(devices);
    g_hash_table_unref(seen);
    update_session_label(tab);
}

const char *selected_string(GtkDropDown *dropdown)
{
    GtkStringObject *item = GTK_STRING_OBJECT(gtk_drop_down_get_selected_item(dropdown));
    return item == NULL ? NULL : gtk_string_object_get_string(item);
}

gboolean baud_is_valid(const char *baud)
{
    if (baud == NULL || baud[0] == '\0') {
        return FALSE;
    }
    for (const char *character = baud; *character != '\0'; ++character) {
        if (!g_ascii_isdigit(*character)) {
            return FALSE;
        }
    }

    errno = 0;
    guint64 value = g_ascii_strtoull(baud, NULL, 10);
    return errno == 0 && value > 0 && value <= G_MAXUINT32;
}

const char *selected_baud(TioTab *tab)
{
    if (gtk_drop_down_get_selected(tab->baud_dropdown) == TIO_GUI_CUSTOM_BAUD_INDEX) {
        return gtk_editable_get_text(GTK_EDITABLE(tab->custom_baud_entry));
    }
    return selected_string(tab->baud_dropdown);
}

void on_baud_changed(GtkDropDown *dropdown, GParamSpec *pspec, gpointer user_data)
{
    (void)pspec;
    TioTab *tab = user_data;
    gboolean custom = gtk_drop_down_get_selected(dropdown) == TIO_GUI_CUSTOM_BAUD_INDEX;
    gtk_widget_set_visible(GTK_WIDGET(tab->custom_baud_entry), custom);
    if (custom) {
        gtk_widget_grab_focus(GTK_WIDGET(tab->custom_baud_entry));
    }
    update_session_label(tab);
}

void select_string(GtkDropDown *dropdown, const char *wanted)
{
    GListModel *model = gtk_drop_down_get_model(dropdown);
    if (model == NULL || wanted == NULL) {
        return;
    }

    guint count = g_list_model_get_n_items(model);
    for (guint index = 0; index < count; ++index) {
        g_autoptr(GtkStringObject) item = g_list_model_get_item(model, index);
        if (g_strcmp0(gtk_string_object_get_string(item), wanted) == 0) {
            gtk_drop_down_set_selected(dropdown, index);
            return;
        }
    }
}

void select_baud(TioTab *tab, const char *baud)
{
    for (guint index = 0; baud_rates[index] != NULL; ++index) {
        if (g_strcmp0(baud_rates[index], baud) == 0) {
            gtk_drop_down_set_selected(tab->baud_dropdown, index);
            gtk_widget_set_visible(GTK_WIDGET(tab->custom_baud_entry), FALSE);
            return;
        }
    }
    gtk_editable_set_text(GTK_EDITABLE(tab->custom_baud_entry), baud != NULL ? baud : "");
    gtk_drop_down_set_selected(tab->baud_dropdown, TIO_GUI_CUSTOM_BAUD_INDEX);
    gtk_widget_set_visible(GTK_WIDGET(tab->custom_baud_entry), TRUE);
}
