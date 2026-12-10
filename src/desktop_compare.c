/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"

gboolean compare_refresh(gpointer data)
{
    SessionCompare *compare = data;
    if (!gtk_check_button_get_active(compare->follow)) return G_SOURCE_CONTINUE;
    g_autoptr(GtkWindow) parent = g_weak_ref_get(&compare->parent);
    TioApp *app = parent ? g_object_get_data(G_OBJECT(parent), "tio-gui") : NULL;
    if (!app || !gtk_widget_get_visible(GTK_WIDGET(parent))) return G_SOURCE_CONTINUE;
    const char *filter = gtk_editable_get_text(GTK_EDITABLE(compare->filter));
    gboolean filter_changed = g_strcmp0(compare->last_filter, filter) != 0;
    if (filter_changed) { g_free(compare->last_filter); compare->last_filter = g_strdup(filter); }
    for (guint side = 0; side < 2; ++side) {
        guint selection = gtk_drop_down_get_selected(compare->sessions[side]);
        TioTab *tab = NULL;
        if (selection < compare->ids->len) {
            guint64 id = g_array_index(compare->ids, guint64, selection);
            for (guint i = 0; i < app->tabs->len; ++i) {
                TioTab *candidate = g_ptr_array_index(app->tabs, i);
                if (candidate->id == id) { tab = candidate; break; }
            }
        }
        guint64 rev = tab ? tio_log_model_revision(tab->log_model) : G_MAXUINT64 - 1;
        if (!filter_changed && compare->selected[side] == selection && compare->revisions[side] == rev) continue;
        compare->selected[side] = selection; compare->revisions[side] = rev;
        GString *text = g_string_new(tab ? "" : _("Session closed. Reopen comparison to choose new sessions."));
        if (tab) {
            const GQueue *entries = tio_log_model_entries(tab->log_model);
            GList *first = entries->tail;
            for (guint i = 1; first && first->prev && i < 200; ++i) first = first->prev;
            for (GList *item = first; item; item = item->next) {
                TioLogEntry *entry = item->data;
                if (*filter && !strstr(entry->text, filter)) continue;
                g_autofree gchar *line = g_strdup_printf("%.3f  %s\n", (double)entry->time_us / 1000000.0, entry->text);
                if (text->len + strlen(line) > 128 * 1024) break;
                g_string_append(text, line);
            }
        }
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(compare->views[side]), text->str, (gint)text->len);
        tio_ui_scroll_text_to_bottom(compare->views[side], NULL);
        g_string_free(text, TRUE);
    }
    return G_SOURCE_CONTINUE;
}

static void compare_free(gpointer data)
{
    SessionCompare *compare = data;
    if (compare->timer) g_source_remove(compare->timer);
    g_weak_ref_clear(&compare->parent); g_array_unref(compare->ids); g_free(compare->last_filter); g_free(compare);
}

void on_compare_sessions(GtkButton *button, gpointer data)
{
    (void)button; TioApp *app = data;
    SessionCompare *compare = g_new0(SessionCompare, 1);
    compare->selected[0] = compare->selected[1] = G_MAXUINT;
    compare->revisions[0] = compare->revisions[1] = G_MAXUINT64;
    g_weak_ref_init(&compare->parent, app->window);
    compare->ids = g_array_new(FALSE, FALSE, sizeof(guint64));
    GtkStringList *names = gtk_string_list_new(NULL);
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *tab = g_ptr_array_index(app->tabs, i);
        g_array_append_val(compare->ids, tab->id);
        gtk_string_list_append(names, gtk_label_get_text(tab->tab_label));
    }
    GtkWidget *window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window), _("Compare sessions"));
    gtk_window_set_transient_for(GTK_WINDOW(window), GTK_WINDOW(app->window));
    gtk_window_set_destroy_with_parent(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), 1100, 650);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(root, 12); gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12); gtk_widget_set_margin_end(root, 12);
    gtk_box_append(GTK_BOX(root), gtk_label_new(_("Read-only raw log comparison · latest 200 entries per session")));
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    compare->follow = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Follow")));
    gtk_check_button_set_active(compare->follow, TRUE);
    compare->filter = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(compare->filter, _("Shared substring filter"));
    gtk_widget_set_hexpand(GTK_WIDGET(compare->filter), TRUE);
    gtk_box_append(GTK_BOX(bar), GTK_WIDGET(compare->follow));
    gtk_box_append(GTK_BOX(bar), GTK_WIDGET(compare->filter));
    gtk_box_append(GTK_BOX(root), bar);
    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_vexpand(paned, TRUE);
    for (guint side = 0; side < 2; ++side) {
        GtkWidget *column = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        compare->sessions[side] = GTK_DROP_DOWN(gtk_drop_down_new(G_LIST_MODEL(g_object_ref(names)), NULL));
        gtk_drop_down_set_selected(compare->sessions[side], MIN(side, app->tabs->len ? app->tabs->len - 1 : 0));
        gtk_box_append(GTK_BOX(column), GTK_WIDGET(compare->sessions[side]));
        compare->views[side] = GTK_TEXT_VIEW(gtk_text_view_new());
        gtk_text_view_set_editable(compare->views[side], FALSE);
        gtk_text_view_set_monospace(compare->views[side], TRUE);
        GtkWidget *scroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(compare->views[side]));
        gtk_widget_set_vexpand(scroll, TRUE);
        gtk_widget_set_hexpand(scroll, TRUE);
        gtk_widget_set_size_request(scroll, 300, 200);
        gtk_box_append(GTK_BOX(column), scroll);
        if (!side) gtk_paned_set_start_child(GTK_PANED(paned), column);
        else gtk_paned_set_end_child(GTK_PANED(paned), column);
    }
    g_object_unref(names);
    gtk_box_append(GTK_BOX(root), paned);
    gtk_window_set_child(GTK_WINDOW(window), root);
    g_object_set_data_full(G_OBJECT(window), "session-compare", compare, compare_free);
    compare->timer = g_timeout_add(250, compare_refresh, compare);
    compare_refresh(compare);
    gtk_window_present(GTK_WINDOW(window));
}

GtkWidget *build_tools_popover(TioApp *app)
{
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_top(root, 8); gtk_widget_set_margin_bottom(root, 8);
    gtk_widget_set_margin_start(root, 8); gtk_widget_set_margin_end(root, 8);
    struct { const char *label; GCallback callback; } items[] = {
        {_("Compare sessions…"), G_CALLBACK(on_compare_sessions)},
        {_("Open recording / replay…"), G_CALLBACK(on_open_replay)},
        {_("Custom highlight rules…"), G_CALLBACK(on_highlight_rules)},
    };
    for (guint i = 0; i < G_N_ELEMENTS(items); ++i) {
        GtkWidget *button = gtk_button_new_with_label(items[i].label);
        gtk_widget_add_css_class(button, "flat");
        gtk_label_set_xalign(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(button))), 0.0F);
        g_signal_connect(button, "clicked", items[i].callback, app);
        gtk_box_append(GTK_BOX(root), button);
    }
    return root;
}
