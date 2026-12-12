/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"
#include "desktop_instrument.h"

typedef struct {
    GWeakRef parent;
    guint64 tab_id;
    GtkWidget *window;
    GtkEntry *entry;
} RenameTab;

static void on_tab_close_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioTab *tab = user_data;
    tio_app_close_tab(tab->app, tab);
}

/* Name the tab after what it is talking to, so several sessions stay apart at
   a glance. Falls back to a number before a device has been picked. */
void update_tab_label(TioTab *tab)
{
    if (tab->tab_label == NULL) {
        return;
    }
    const char *device = tab->observed_device ? tab->observed_device : selected_string(tab->device_dropdown);
    const char *baud = selected_baud(tab);
    g_autofree gchar *text = NULL;
    if (device != NULL && device[0] != '\0') {
        g_autofree gchar *base = g_path_get_basename(device);
        text = baud != NULL && baud[0] != '\0' ? g_strdup_printf("%s · %s", base, baud)
                                               : g_strdup(base);
    } else {
        guint position = 1;
        for (guint index = 0; index < tab->app->tabs->len; ++index) {
            if (g_ptr_array_index(tab->app->tabs, index) == tab) {
                position = index + 1;
                break;
            }
        }
        text = g_strdup_printf(_("Session %u"), position);
    }
    tio_ui_set_label_if_changed(tab->tab_label, tab->config.tab_name && *tab->config.tab_name ? tab->config.tab_name : text);
    g_autofree gchar *tooltip = tab->config.tab_name && *tab->config.tab_name
        ? g_strdup_printf("%s\n%s", tab->config.tab_name, text) : g_strdup(text);
    tio_ui_set_tooltip_if_changed(GTK_WIDGET(tab->tab_label), tooltip);
}

static void rename_tab_free(gpointer data)
{
    RenameTab *rename = data;
    g_weak_ref_clear(&rename->parent);
    g_free(rename);
}

static void rename_tab_apply(GtkButton *button, gpointer data)
{
    (void)button;
    RenameTab *rename = data;
    g_autoptr(GtkWindow) parent = g_weak_ref_get(&rename->parent);
    TioApp *app = parent ? g_object_get_data(G_OBJECT(parent), "tio-gui") : NULL;
    if (app && gtk_widget_get_visible(GTK_WIDGET(parent))) {
        for (guint i = 0; i < app->tabs->len; ++i) {
            TioTab *tab = g_ptr_array_index(app->tabs, i);
            if (tab->id != rename->tab_id) continue;
            g_free(tab->config.tab_name);
            tab->config.tab_name = g_strdup(gtk_editable_get_text(GTK_EDITABLE(rename->entry)));
            g_strstrip(tab->config.tab_name);
            update_tab_label(tab);
            break;
        }
    }
    gtk_window_destroy(GTK_WINDOW(rename->window));
}

static void on_tab_rename(GtkGestureClick *gesture, int presses, double x, double y, gpointer data)
{
    (void)gesture; (void)presses; (void)x; (void)y;
    TioTab *tab = data;
    RenameTab *rename = g_new0(RenameTab, 1);
    g_weak_ref_init(&rename->parent, tab->app->window);
    rename->tab_id = tab->id;
    rename->window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(rename->window), _("Rename session"));
    gtk_window_set_transient_for(GTK_WINDOW(rename->window), GTK_WINDOW(tab->app->window));
    gtk_window_set_destroy_with_parent(GTK_WINDOW(rename->window), TRUE);
    gtk_window_set_modal(GTK_WINDOW(rename->window), TRUE);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 16); gtk_widget_set_margin_bottom(box, 16);
    gtk_widget_set_margin_start(box, 16); gtk_widget_set_margin_end(box, 16);
    GtkWidget *hint = gtk_label_new(_("Leave blank to use the device name."));
    tio_adaptive_label_configure(GTK_LABEL(hint));
    gtk_box_append(GTK_BOX(box), hint);
    rename->entry = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_max_length(rename->entry, 64);
    gtk_editable_set_text(GTK_EDITABLE(rename->entry), tab->config.tab_name ? tab->config.tab_name : "");
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(rename->entry));
    GtkWidget *save = gtk_button_new_with_label(_("Save"));
    gtk_box_append(GTK_BOX(box), save);
    g_signal_connect(save, "clicked", G_CALLBACK(rename_tab_apply), rename);
    gtk_window_set_child(GTK_WINDOW(rename->window), box);
    g_object_set_data_full(G_OBJECT(rename->window), "rename-tab", rename, rename_tab_free);
    tio_adaptive_window_clamp_min(GTK_WINDOW(rename->window));
    gtk_window_present(GTK_WINDOW(rename->window));
}

void on_notebook_switch_page(GtkNotebook *notebook, GtkWidget *page,
                                    guint number, gpointer user_data)
{
    (void)notebook; (void)number;
    TioApp *app = user_data;
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *tab = g_ptr_array_index(app->tabs, i);
        if (tab->content == page) { app->active = tab; update_settings_previews(tab); return; }
    }
}

void on_notebook_reordered(GtkNotebook *notebook, GtkWidget *page, guint number, gpointer data)
{
    (void)page; (void)number;
    TioApp *app = data;
    GPtrArray *ordered = g_ptr_array_new();
    for (gint i = 0; i < gtk_notebook_get_n_pages(notebook); ++i) {
        GtkWidget *child = gtk_notebook_get_nth_page(notebook, i);
        for (guint j = 0; j < app->tabs->len; ++j) {
            TioTab *tab = g_ptr_array_index(app->tabs, j);
            if (tab->content == child) { g_ptr_array_add(ordered, tab); break; }
        }
    }
    g_ptr_array_unref(app->tabs); app->tabs = ordered;
    gint current = gtk_notebook_get_current_page(notebook);
    if (current >= 0 && (guint)current < app->tabs->len) app->active = g_ptr_array_index(app->tabs, (guint)current);
}

TioTab *tio_app_add_tab(TioApp *app)
{
    TioTab *tab = tio_tab_new(app);
    g_ptr_array_add(app->tabs, tab);
    apply_console_fonts(app);
    GtkEventController *zoom = gtk_event_controller_scroll_new(
        GTK_EVENT_CONTROLLER_SCROLL_VERTICAL | GTK_EVENT_CONTROLLER_SCROLL_DISCRETE);
    gtk_event_controller_set_propagation_phase(zoom, GTK_PHASE_CAPTURE);
    g_signal_connect(zoom, "scroll", G_CALLBACK(on_console_zoom), tab);
    gtk_widget_add_controller(GTK_WIDGET(tab->terminal_stack), zoom);

    GtkWidget *label_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    tab->tab_label = GTK_LABEL(gtk_label_new(""));
    gtk_widget_set_valign(label_box, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(label_box, 1);
    gtk_widget_set_margin_bottom(label_box, 1);
    gtk_box_append(GTK_BOX(label_box), tio_ui_tab_caption(tab->tab_label));
    GtkGesture *rename = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rename), 3);
    g_signal_connect(rename, "pressed", G_CALLBACK(on_tab_rename), tab);
    gtk_widget_add_controller(GTK_WIDGET(tab->tab_label), GTK_EVENT_CONTROLLER(rename));

    GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_button_set_has_frame(GTK_BUTTON(close), FALSE);
    gtk_widget_set_tooltip_text(close, _("Close this session"));
    g_signal_connect(close, "clicked", G_CALLBACK(on_tab_close_clicked), tab);
    gtk_box_append(GTK_BOX(label_box), close);

    gint page = gtk_notebook_append_page(app->notebook, tab->content, label_box);
    gtk_notebook_set_tab_reorderable(app->notebook, tab->content, TRUE);
    update_tab_label(tab);
    gtk_notebook_set_current_page(app->notebook, page);
    app->active = tab;
    return tab;
}

static gboolean close_tab_after_io(gpointer data)
{
    TioTab *tab = data;
    if (tab->child_pid > 0 || tab->spawn_pending || tab->log_closing || !tio_capture_finished(tab->capture)) return G_SOURCE_CONTINUE;
    tab->deferred_close_timer = 0;
    tio_app_finish_close_tab(tab->app, tab);
    return G_SOURCE_REMOVE;
}

void tio_app_finish_close_tab(TioApp *app, TioTab *tab)
{
    desktop_instrument_lines_cancel(tab);
    tab->close_requested = TRUE;
    raw_tap_stop(tab);
    if (tab->child_pid > 0 || tab->spawn_pending || tab->log_closing || !tio_capture_finished(tab->capture)) {
        gtk_widget_set_sensitive(tab->content, FALSE);
        if (!tab->deferred_close_timer) tab->deferred_close_timer = g_timeout_add(50, close_tab_after_io, tab);
        return;
    }
    g_signal_handlers_disconnect_by_data(tab->terminal, tab);
    g_signal_handlers_disconnect_by_data(app->show_all_ttys_check, tab);
    /* Closing the final tab also closes the window. Capture shared preferences
       while an active tab still exists, before the close-request save runs. */
    if (app->tabs->len == 1) capture_all_settings(tab);
    gint page = gtk_notebook_page_num(app->notebook, tab->content);
    g_ptr_array_remove(app->tabs, tab);
    if (page >= 0) {
        gtk_notebook_remove_page(app->notebook, page);
    }
    if (app->active == tab) {
        app->active = NULL;
    }
    tio_tab_free(tab);

    gint current = gtk_notebook_get_current_page(app->notebook);
    if (current >= 0 && (guint)current < app->tabs->len) {
        app->active = g_ptr_array_index(app->tabs, (guint)current);
    }
    /* The last session closing takes the window with it. */
    if (app->tabs->len == 0) {
        gtk_window_close(GTK_WINDOW(app->window));
    } else {
        for (guint index = 0; index < app->tabs->len; ++index) {
            update_tab_label(g_ptr_array_index(app->tabs, index));
        }
    }
}

static gboolean close_tab_after_dialog(gpointer data)
{
    TabRequest *request = data;
    g_autoptr(GtkWindow) window = g_weak_ref_get(&request->window);
    TioTab *tab = tab_request_resolve(request, window);
    if (tab) tio_app_finish_close_tab(tab->app, tab);
    return G_SOURCE_REMOVE;
}

static void on_close_tab_response(GObject *source, GAsyncResult *result, gpointer user_data)
{
    g_autoptr(TabRequest) request = user_data;
    g_autoptr(GtkWindow) window = g_weak_ref_get(&request->window);
    TioTab *tab = tab_request_resolve(request, window);
    g_autoptr(GError) error = NULL;
    int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, &error);
    if (!tab) return;
    if (choice != 1) {
        return;
    }
    if (tab->child_pid > 0) {
        desktop_instrument_lines_cancel(tab);
        (void)kill(tab->child_pid, SIGHUP);
    }
    /* The last tab closes the dialog's parent window. Let GTK finish removing
       its transient-parent handlers first; resolve the tab weakly on the idle
       callback so another close cannot leave a stale session pointer. */
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, close_tab_after_dialog,
                    tab_request_new(tab, NULL), (GDestroyNotify)tab_request_free);
}

/* A session that is still connected or still writing a log is not closed on a
   stray click. */
void tio_app_close_tab(TioApp *app, TioTab *tab)
{
    if (tab->child_pid <= 0 && !tab->spawn_pending && !tab->log_closing && tio_capture_finished(tab->capture) && tab->log_path == NULL) {
        tio_app_finish_close_tab(app, tab);
        return;
    }

    GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", _("Close this session?"));
    const char *device = selected_string(tab->device_dropdown);
    g_autofree gchar *detail =
        tab->child_pid > 0
            ? g_strdup_printf(_("tio is still connected to %s."),
                              device != NULL ? device : _("the serial device"))
            : g_strdup(_("The session log is still open."));
    gtk_alert_dialog_set_detail(dialog, detail);
    const char *buttons[] = {_("Cancel"), _("Close"), NULL};
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_set_default_button(dialog, 0);
    gtk_alert_dialog_choose(dialog,
                            GTK_WINDOW(app->window),
                            NULL,
                            on_close_tab_response,
                            tab_request_new(tab, NULL));
    g_object_unref(dialog);
}

void action_new_tab(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    (void)action;
    (void)parameter;
    (void)tio_app_add_tab(user_data);
}

void action_close_tab(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    (void)action;
    (void)parameter;
    TioApp *app = user_data;
    if (app->active != NULL) {
        tio_app_close_tab(app, app->active);
    }
}

void action_next_tab(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    (void)action;
    (void)parameter;
    TioApp *app = user_data;
    gtk_notebook_next_page(app->notebook);
}

void action_previous_tab(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    (void)action;
    (void)parameter;
    TioApp *app = user_data;
    gtk_notebook_prev_page(app->notebook);
}
