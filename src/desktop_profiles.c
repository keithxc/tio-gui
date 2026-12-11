/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"

typedef struct {
    TabRequest *request;
    GtkWidget *window;
    GtkEntry *name_entry;
    GtkLabel *hint_label;
} ProfileNameDialog;

typedef enum {
    TIO_GUI_PROFILE_SAVE_NEW,
    TIO_GUI_PROFILE_SAVE_DUPLICATE,
} TioProfileSaveMode;

void on_profile_row_activated(GtkListBox *list, GtkListBoxRow *row, gpointer user_data)
{
    (void)list;
    TioTab *tab = user_data;
    const char *name = g_object_get_data(G_OBJECT(row), "profile-name");
    TioProfile *profile = tio_settings_find_profile(&tab->app->settings, name);
    if (profile == NULL) {
        return;
    }

    apply_session_config(tab, &profile->session);
    g_free(tab->app->settings.active_profile);
    tab->app->settings.active_profile = g_strdup(name);
    refresh_profile_ui(tab);
    gtk_popover_popdown(tab->profile_popover);

    g_autofree gchar *message = g_strdup_printf(_("Loaded profile “%s”"), name);
    set_status(tab, message);
}

void refresh_profile_ui(TioTab *tab)
{
    GtkWidget *child = NULL;
    while ((child = gtk_widget_get_first_child(GTK_WIDGET(tab->profile_list))) != NULL) {
        gtk_list_box_remove(tab->profile_list, child);
    }

    for (guint index = 0; index < tab->app->settings.profiles->len; ++index) {
        const TioProfile *profile = g_ptr_array_index(tab->app->settings.profiles, index);
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *label = gtk_label_new(profile->name);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0F);
        gtk_widget_set_margin_top(label, 4);
        gtk_widget_set_margin_bottom(label, 4);
        gtk_widget_set_margin_start(label, 6);
        gtk_widget_set_margin_end(label, 6);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
        g_object_set_data_full(G_OBJECT(row),
                               "profile-name",
                               g_strdup(profile->name),
                               g_free);
        gtk_list_box_append(tab->profile_list, row);
    }

    gboolean has_profiles = tab->app->settings.profiles->len > 0;
    gtk_widget_set_visible(GTK_WIDGET(tab->profile_list), has_profiles);
    gtk_widget_set_visible(GTK_WIDGET(tab->profile_empty_label), !has_profiles);

    TioProfile *active = tio_settings_find_profile(&tab->app->settings, tab->app->settings.active_profile);
    if (active == NULL) {
        g_clear_pointer(&tab->app->settings.active_profile, g_free);
    }
    gtk_menu_button_set_label(tab->profile_button,
                              active != NULL ? active->name : _("Profile"));
    gtk_widget_set_sensitive(GTK_WIDGET(tab->profile_update_button), active != NULL);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->profile_duplicate_button), active != NULL);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->profile_delete_button), active != NULL);
}

static void on_profile_name_cancel(GtkButton *button, gpointer user_data)
{
    (void)button;
    ProfileNameDialog *dialog = user_data;
    gtk_window_destroy(GTK_WINDOW(dialog->window));
}

static void on_profile_name_save(GtkButton *button, gpointer user_data)
{
    (void)button;
    ProfileNameDialog *dialog = user_data;
    g_autoptr(GtkWindow) parent = g_weak_ref_get(&dialog->request->window);
    TioTab *tab = tab_request_resolve(dialog->request, parent);
    if (!tab) { gtk_window_destroy(GTK_WINDOW(dialog->window)); return; }

    g_autofree gchar *name =
        g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(dialog->name_entry))));
    if (name[0] == '\0') {
        gtk_label_set_text(dialog->hint_label, _("Enter a profile name"));
        return;
    }
    if (strchr(name, '[') != NULL || strchr(name, ']') != NULL) {
        gtk_label_set_text(dialog->hint_label, _("A profile name cannot contain [ or ]"));
        return;
    }
    if (tio_settings_find_profile(&tab->app->settings, name) != NULL) {
        gtk_label_set_text(dialog->hint_label, _("That profile name is already in use"));
        return;
    }

    TioSessionConfig captured;
    tio_session_config_init(&captured);
    capture_session_config(tab, &captured);
    tio_settings_store_profile(&tab->app->settings, name, &captured);
    tio_session_config_clear(&captured);

    g_free(tab->app->settings.active_profile);
    tab->app->settings.active_profile = g_strdup(name);
    refresh_profile_ui(tab);

    g_autoptr(GError) error = NULL;
    if (!tio_settings_save(&tab->app->settings, &error)) {
        g_warning("Could not save profile: %s", error->message);
    }

    g_autofree gchar *message = g_strdup_printf(_("Saved profile “%s”"), name);
    set_status(tab, message);
    gtk_window_destroy(GTK_WINDOW(dialog->window));
}

static void profile_name_free(gpointer data)
{
    ProfileNameDialog *dialog = data;
    tab_request_free(dialog->request);
    g_free(dialog);
}

static void present_profile_name_dialog(TioTab *tab, TioProfileSaveMode mode)
{
    ProfileNameDialog *dialog = g_new0(ProfileNameDialog, 1);
    dialog->request = tab_request_new(tab, NULL);
    dialog->window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dialog->window),
                         mode == TIO_GUI_PROFILE_SAVE_DUPLICATE ? _("Duplicate profile")
                                                                : _("Save profile"));
    gtk_window_set_transient_for(GTK_WINDOW(dialog->window), GTK_WINDOW(tab->app->window));
    gtk_window_set_modal(GTK_WINDOW(dialog->window), TRUE);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog->window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(dialog->window), 380, 120);
    g_object_set_data_full(G_OBJECT(dialog->window), "profile-dialog", dialog, profile_name_free);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(root, 12);
    gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12);
    gtk_widget_set_margin_end(root, 12);
    gtk_window_set_child(GTK_WINDOW(dialog->window), root);

    gtk_box_append(GTK_BOX(root),
                   make_label(_("The profile stores the device, serial settings, logging "
                                "options and quick buttons shown right now.")));

    dialog->name_entry = GTK_ENTRY(gtk_entry_new());
    gtk_entry_set_placeholder_text(dialog->name_entry, _("Profile name"));
    gtk_entry_set_activates_default(dialog->name_entry, TRUE);
    if (mode == TIO_GUI_PROFILE_SAVE_DUPLICATE && tab->app->settings.active_profile != NULL) {
        g_autofree gchar *suggestion =
            g_strdup_printf(_("%s copy"), tab->app->settings.active_profile);
        gtk_editable_set_text(GTK_EDITABLE(dialog->name_entry), suggestion);
    }
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(dialog->name_entry));

    dialog->hint_label = GTK_LABEL(make_label(""));
    gtk_widget_add_css_class(GTK_WIDGET(dialog->hint_label), "dim-label");
    gtk_box_append(GTK_BOX(root), GTK_WIDGET(dialog->hint_label));

    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(actions, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label(_("Cancel"));
    GtkWidget *save = gtk_button_new_with_label(_("Save"));
    gtk_widget_add_css_class(save, "suggested-action");
    gtk_box_append(GTK_BOX(actions), cancel);
    gtk_box_append(GTK_BOX(actions), save);
    gtk_box_append(GTK_BOX(root), actions);

    g_signal_connect(cancel, "clicked", G_CALLBACK(on_profile_name_cancel), dialog);
    g_signal_connect(save, "clicked", G_CALLBACK(on_profile_name_save), dialog);
    g_signal_connect_swapped(dialog->name_entry, "activate", G_CALLBACK(gtk_widget_activate), save);

    tio_adaptive_window_clamp_min(GTK_WINDOW(dialog->window));
    gtk_window_present(GTK_WINDOW(dialog->window));
    gtk_widget_grab_focus(GTK_WIDGET(dialog->name_entry));
}

void on_profile_save_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioTab *tab = user_data;
    gtk_popover_popdown(tab->profile_popover);
    present_profile_name_dialog(tab, TIO_GUI_PROFILE_SAVE_NEW);
}

void on_profile_duplicate_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioTab *tab = user_data;
    gtk_popover_popdown(tab->profile_popover);
    present_profile_name_dialog(tab, TIO_GUI_PROFILE_SAVE_DUPLICATE);
}

void on_profile_update_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioTab *tab = user_data;
    if (tab->app->settings.active_profile == NULL) {
        return;
    }

    TioSessionConfig captured;
    tio_session_config_init(&captured);
    capture_session_config(tab, &captured);
    tio_settings_store_profile(&tab->app->settings, tab->app->settings.active_profile, &captured);
    tio_session_config_clear(&captured);

    g_autoptr(GError) error = NULL;
    if (!tio_settings_save(&tab->app->settings, &error)) {
        g_warning("Could not save profile: %s", error->message);
    }

    g_autofree gchar *message =
        g_strdup_printf(_("Updated profile “%s”"), tab->app->settings.active_profile);
    set_status(tab, message);
    gtk_popover_popdown(tab->profile_popover);
}

static void on_profile_delete_response(GObject *source, GAsyncResult *result, gpointer user_data)
{
    g_autoptr(TabRequest) request = user_data;
    g_autoptr(GtkWindow) window = g_weak_ref_get(&request->window);
    TioTab *tab = tab_request_resolve(request, window);
    const char *name = request->text;

    g_autoptr(GError) error = NULL;
    int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, &error);
    if (!tab || error != NULL || choice != 1 || name == NULL) {
        return;
    }

    tio_settings_remove_profile(&tab->app->settings, name);
    if (g_strcmp0(tab->app->settings.active_profile, name) == 0) {
        g_clear_pointer(&tab->app->settings.active_profile, g_free);
    }
    refresh_profile_ui(tab);

    g_autoptr(GError) save_error = NULL;
    if (!tio_settings_save(&tab->app->settings, &save_error)) {
        g_warning("Could not save profiles: %s", save_error->message);
    }

    g_autofree gchar *message = g_strdup_printf(_("Deleted profile “%s”"), name);
    set_status(tab, message);
}

void on_profile_delete_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioTab *tab = user_data;
    if (tab->app->settings.active_profile == NULL) {
        return;
    }

    gtk_popover_popdown(tab->profile_popover);
    g_free(tab->pending_profile_delete);
    tab->pending_profile_delete = g_strdup(tab->app->settings.active_profile);

    g_autofree gchar *question =
        g_strdup_printf(_("Delete profile “%s”?"), tab->app->settings.active_profile);
    g_autoptr(GtkAlertDialog) dialog = gtk_alert_dialog_new("%s", question);
    const char *buttons[] = {_("Cancel"), _("Delete"), NULL};
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_set_default_button(dialog, 0);
    gtk_alert_dialog_choose(dialog,
                            GTK_WINDOW(tab->app->window),
                            NULL,
                            on_profile_delete_response,
                            tab_request_new(tab, tab->app->settings.active_profile));
}

/* ----------------------------------------------------------------- session */
