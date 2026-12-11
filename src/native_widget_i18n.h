/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include "native_i18n.h"

static inline const char *translated_label(GtkWidget *widget, const char *key, const char *value)
{
    const char *id = g_object_get_data(G_OBJECT(widget), key);
    const char *translated = native_retranslate(&id, value);
    g_object_set_data(G_OBJECT(widget), key, (gpointer)id);
    return translated;
}
static inline void native_translate_widgets(GtkWidget *widget)
{
    if (!widget || g_object_get_data(G_OBJECT(widget), "user-content")) return;
    const char *tooltip = gtk_widget_get_tooltip_text(widget);
    if (tooltip) { g_autofree gchar *copy = g_strdup(translated_label(widget, "i18n-tooltip", tooltip)); gtk_widget_set_tooltip_text(widget, copy); }
    if (GTK_IS_STACK(widget)) {
        for (GtkWidget *page = gtk_widget_get_first_child(widget); page; page = gtk_widget_get_next_sibling(page)) {
            GtkStackPage *item = gtk_stack_get_page(GTK_STACK(widget), page);
            const char *id = g_object_get_data(G_OBJECT(item), "i18n-title");
            const char *title = gtk_stack_page_get_title(item);
            if (title) {
                g_autofree gchar *copy = g_strdup(native_retranslate(&id, title));
                g_object_set_data(G_OBJECT(item), "i18n-title", (gpointer)id);
                gtk_stack_page_set_title(item, copy);
            }
        }
    }
    if (GTK_IS_MENU_BUTTON(widget) && gtk_menu_button_get_label(GTK_MENU_BUTTON(widget))) {
        const char *label = gtk_menu_button_get_label(GTK_MENU_BUTTON(widget));
        g_autofree gchar *copy = g_strdup(translated_label(widget, "i18n-label", label));
        gtk_menu_button_set_label(GTK_MENU_BUTTON(widget), copy);
        GtkPopover *popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(widget));
        if (popover) native_translate_widgets(GTK_WIDGET(popover));
        return;
    }
    if (GTK_IS_EXPANDER(widget)) {
        const char *label = gtk_expander_get_label(GTK_EXPANDER(widget));
        g_autofree gchar *copy = g_strdup(translated_label(widget, "i18n-label", label));
        gtk_expander_set_label(GTK_EXPANDER(widget), copy);
        GtkWidget *child = gtk_expander_get_child(GTK_EXPANDER(widget));
        if (child) native_translate_widgets(child);
        return;
    }
    if (GTK_IS_DROP_DOWN(widget)) {
        GListModel *model = gtk_drop_down_get_model(GTK_DROP_DOWN(widget));
        if (GTK_IS_STRING_LIST(model)) {
            guint selected = gtk_drop_down_get_selected(GTK_DROP_DOWN(widget));
            guint count = g_list_model_get_n_items(model); gchar **items = g_new0(gchar *, count + 1);
            for (guint i = 0; i < count; i++) {
                g_autofree gchar *key = g_strdup_printf("i18n-choice-%u", i);
                items[i] = g_strdup(translated_label(widget, key, gtk_string_list_get_string(GTK_STRING_LIST(model), i)));
            }
            GtkStringList *replacement = gtk_string_list_new((const char *const *)items);
            g_object_freeze_notify(G_OBJECT(widget));
            gtk_drop_down_set_model(GTK_DROP_DOWN(widget), G_LIST_MODEL(replacement));
            gtk_drop_down_set_selected(GTK_DROP_DOWN(widget), selected);
            g_object_thaw_notify(G_OBJECT(widget));
            g_object_unref(replacement); g_strfreev(items);
        }
        return;
    }
    if (GTK_IS_ENTRY(widget)) {
        const char *placeholder = gtk_entry_get_placeholder_text(GTK_ENTRY(widget));
        if (placeholder) { g_autofree gchar *copy = g_strdup(translated_label(widget, "i18n-placeholder", placeholder)); gtk_entry_set_placeholder_text(GTK_ENTRY(widget), copy); }
        return;
    }
    if (GTK_IS_SEARCH_ENTRY(widget)) {
        gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(widget), _("Search terminal…")); return;
    }
    if (GTK_IS_LABEL(widget)) {
        const char *device = g_object_get_data(G_OBJECT(widget), "i18n-device");
        if (device) {
            const char *id = g_object_get_data(G_OBJECT(widget), "i18n-event");
            g_autofree gchar *message = g_strdup_printf("%s — %s", device, native_translate(id));
            gtk_label_set_text(GTK_LABEL(widget), message);
            return;
        }
        g_autofree gchar *copy = g_strdup(translated_label(widget, "i18n-label", gtk_label_get_text(GTK_LABEL(widget))));
        gtk_label_set_text(GTK_LABEL(widget), copy); return;
    }
    if (GTK_IS_BUTTON(widget) && gtk_button_get_label(GTK_BUTTON(widget))) {
        g_autofree gchar *copy = g_strdup(translated_label(widget, "i18n-label", gtk_button_get_label(GTK_BUTTON(widget))));
        gtk_button_set_label(GTK_BUTTON(widget), copy); return;
    }
    if (GTK_IS_CHECK_BUTTON(widget)) {
        g_autofree gchar *copy = g_strdup(translated_label(widget, "i18n-label", gtk_check_button_get_label(GTK_CHECK_BUTTON(widget))));
        gtk_check_button_set_label(GTK_CHECK_BUTTON(widget), copy); return;
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) native_translate_widgets(child);
}
