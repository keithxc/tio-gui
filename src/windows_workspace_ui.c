/* SPDX-License-Identifier: GPL-3.0-only */
#include "windows_workspace_ui.h"
#include "windows_console_runtime.h"
#include "highlight_editor.h"
#include "highlight_rules.h"
#include "log_rotation_controls.h"
#include "native_widget_i18n.h"
#include "workspace_profile.h"
#include "workspace_profile_ui.h"
#include "windows_console_tabs.h"
#include "win_bench.h"

static GtkWidget *action(GtkWidget *box, const char *id, GCallback callback, gpointer data)
{
    GtkWidget *button = tio_ui_message(gtk_button_new_with_label(_(id)), "i18n-label", id);
    append(box, button);
    if (callback) g_signal_connect(button, "clicked", callback, data);
    return button;
}
static GtkWidget *app_action(GtkWidget *box, const char *id, GCallback callback, App *app)
{
    GtkWidget *button = action(box, id, NULL, NULL);
    g_signal_connect_object(button, "clicked", callback, app->window, 0); return button;
}
static App *resolve(GtkWindow *window)
{
    App *app = g_object_get_data(G_OBJECT(window), "tio-gui");
    return app && !app->closing ? app : NULL;
}
static void snapshot_tabs(App *app, TioSettings *settings)
{
    tio_settings_clear_tabs(settings);
    for (guint i = 0; i < app->tabs->len; ++i) {
        Tab *tab = g_ptr_array_index(app->tabs, i);
        windows_console_snapshot(tab); tio_settings_add_tab(settings, &tab->config);
    }
}
static gboolean save_candidate(App *app, TioSettings *settings, GError **error)
{
    g_autofree gchar *directory = g_path_get_dirname(app->settings_path);
    if (g_mkdir_with_parents(directory, 0700) < 0) {
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
        return FALSE;
    }
    return tio_settings_save_to_store(settings, app->settings_path, error);
}
static void apply_rules(App *app)
{
    for (guint i = 0; i < app->tabs->len; ++i) {
        Tab *tab = g_ptr_array_index(app->tabs, i);
        if (!tab->closing) tio_highlighter_rules(tab->highlighter, app->settings.highlight_rules, NULL);
    }
}
typedef struct {
    GWeakRef owner;
    GtkWidget *editor;
    GtkLabel *feedback;
    gchar *original;
} RuleEditor;
static void rule_editor_free(gpointer data)
{
    RuleEditor *editor = data; g_weak_ref_clear(&editor->owner);
    g_free(editor->original); g_free(editor);
}
static void rules_apply(GtkButton *button, gpointer data)
{
    (void)button; RuleEditor *editor = data;
    g_autoptr(GtkWindow) owner = g_weak_ref_get(&editor->owner);
    App *app = owner ? resolve(owner) : NULL; if (!app) return;
    /* An import or another editor must not be silently overwritten. */
    if (g_strcmp0(editor->original, app->settings.highlight_rules)) {
        gtk_label_set_text(editor->feedback, _("Highlight rules changed. Reopen the editor before saving.")); return;
    }
    g_autoptr(GError) error = NULL;
    g_autofree gchar *rules = tio_highlight_editor_text(editor->editor, &error);
    if (!rules || !tio_highlight_rules_validate(rules, &error)) {
        gtk_label_set_text(editor->feedback, error ? error->message : _("Invalid highlight rules")); return;
    }
    gchar *previous = app->settings.highlight_rules;
    app->settings.highlight_rules = g_strdup(rules);
    if (!windows_console_save(app, &error)) {
        g_free(app->settings.highlight_rules); app->settings.highlight_rules = previous;
        gtk_label_set_text(editor->feedback, error->message); return;
    }
    g_free(previous); apply_rules(app);
    replace(&editor->original, rules); gtk_label_set_text(editor->feedback, _("Highlight rules saved"));
}
static void rules_open(GtkButton *button, gpointer data)
{
    (void)button; App *app = resolve(GTK_WINDOW(data)); if (!app) return;
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(window, _("Highlight rules"));
    tio_ui_message(GTK_WIDGET(window), "i18n-title", "Highlight rules");
    gtk_window_set_transient_for(window, app->window); gtk_window_set_destroy_with_parent(window, TRUE);
    gtk_window_set_default_size(window, 640, 500);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8); tio_ui_margins(box, 12);
    gtk_window_set_child(window, box);
    RuleEditor *editor = g_new0(RuleEditor, 1); g_weak_ref_init(&editor->owner, app->window);
    editor->original = g_strdup(app->settings.highlight_rules);
    editor->editor = tio_highlight_editor_new(editor->original, windows_console_native_translate);
    GtkWidget *scroll = gtk_scrolled_window_new(); gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), editor->editor); append(box, scroll);
    editor->feedback = GTK_LABEL(gtk_label_new("")); tio_ui_wrap_label(editor->feedback, 60);
    g_object_set_data(G_OBJECT(editor->feedback), "user-content", GINT_TO_POINTER(1));
    append(box, GTK_WIDGET(editor->feedback));
    GtkWidget *apply = action(box, N_("Apply"), G_CALLBACK(rules_apply), editor);
    gtk_widget_add_css_class(apply, "suggested-action");
    gtk_widget_set_halign(apply, GTK_ALIGN_END);
    /* Keep callback data alive even if a caller retains the root separately. */
    g_object_set_data_full(G_OBJECT(box), "windows-rule-editor", editor, rule_editor_free);
    tio_adaptive_window_clamp_min(window); gtk_window_present(window);
}

static void profile_selected(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)spec; Tab *tab = data;
    GtkStringObject *selected = gtk_drop_down_get_selected_item(GTK_DROP_DOWN(object));
    if (!tab->closing && selected) text(tab->profile, gtk_string_object_get_string(selected));
}
void windows_workspace_refresh(App *app)
{
    for (guint i = 0; i < app->tabs->len; ++i) {
        Tab *tab = g_ptr_array_index(app->tabs, i);
        GtkDropDown *dropdown = g_object_get_data(G_OBJECT(tab->page), "workspace-saved-profiles");
        if (!dropdown || tab->closing) continue;
        GtkStringList *names = gtk_string_list_new(NULL); guint selected = GTK_INVALID_LIST_POSITION;
        for (guint j = 0; j < app->settings.profiles->len; ++j) {
            TioProfile *profile = g_ptr_array_index(app->settings.profiles, j);
            gtk_string_list_append(names, profile->name);
            if (!g_strcmp0(profile->name, entry(tab->profile))) selected = j;
        }
        g_signal_handlers_block_by_func(dropdown, profile_selected, tab);
        tio_ui_sync_string_dropdown(dropdown, names, selected);
        g_signal_handlers_unblock_by_func(dropdown, profile_selected, tab);
        g_object_unref(names);
    }
}

static gboolean workspace_apply(const TioSettings *candidate, gpointer data, GError **error)
{
    App *app = resolve(GTK_WINDOW(data));
    if (!app) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CLOSED, _("The application is closing")); return FALSE;
    }
    for (guint i = 0; i < app->tabs->len; ++i) {
        Tab *tab = g_ptr_array_index(app->tabs, i);
        if (tab->closing || tab->stopping || tab->serial || tab->log_closing || win_bench_pending(tab)) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY,
                _("Disconnect all sessions and finish recording before importing a workspace")); return FALSE;
        }
    }
    TioSettings next;
    tio_settings_init(&next);
    if (!tio_workspace_profile_copy(&next, candidate, error) || !save_candidate(app, &next, error)) {
        tio_settings_clear(&next);
        return FALSE;
    }
    /* Save the validated snapshot before replacing any disconnected tabs. */
    while (app->tabs->len) {
        guint last = app->tabs->len - 1;
        Tab *tab = g_ptr_array_index(app->tabs, last);
        int page = gtk_notebook_page_num(app->notebook, tab->page);
        g_ptr_array_remove_index(app->tabs, last);
        windows_console_tab_free(tab);
        gtk_notebook_remove_page(app->notebook, page);
    }
    tio_settings_clear(&app->settings);
    app->settings = next;
    for (guint i = 0; i < app->settings.tab_configs->len; ++i)
        windows_console_new_tab(app, g_ptr_array_index(app->settings.tab_configs, i));
    if (!app->tabs->len) windows_console_new_tab(app, &app->settings.defaults);
    windows_workspace_refresh(app);
    return TRUE;
}
static void workspace_choose(GtkButton *button, gpointer data)
{
    App *app = resolve(GTK_WINDOW(data)); if (!app) return;
    snapshot_tabs(app, &app->settings);
    gboolean exporting = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "workspace-export"));
    tio_workspace_profile_choose(app->window, &app->settings, exporting, workspace_apply, app->window);
}
static void portable_actions(App *app, GtkWidget *box)
{
    GtkWidget *actions = tio_ui_wrap_row(6); append(box, actions);
    GtkWidget *export = app_action(actions, N_("Export portable workspace…"), G_CALLBACK(workspace_choose), app);
    g_object_set_data(G_OBJECT(export), "workspace-export", GINT_TO_POINTER(1));
    gtk_widget_set_hexpand(export, TRUE);
    GtkWidget *import = app_action(actions, N_("Import portable workspace…"), G_CALLBACK(workspace_choose), app);
    gtk_widget_set_hexpand(import, TRUE);
}
void windows_workspace_profiles(Tab *tab, GtkWidget *box)
{
    GtkDropDown *profiles = GTK_DROP_DOWN(gtk_drop_down_new(NULL, NULL));
    tio_adaptive_dropdown_configure(profiles, FALSE);
    g_object_set_data(G_OBJECT(profiles), "user-content", GINT_TO_POINTER(1));
    gtk_accessible_update_property(GTK_ACCESSIBLE(profiles), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Saved profiles"), -1);
    gtk_box_prepend(GTK_BOX(box), GTK_WIDGET(profiles));
    g_object_set_data(G_OBJECT(tab->page), "workspace-saved-profiles", profiles);
    g_signal_connect(profiles, "notify::selected", G_CALLBACK(profile_selected), tab);
    windows_workspace_refresh(tab->app);
    append(box, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL)); portable_actions(tab->app, box);
}
void windows_workspace_preferences(App *app, GtkWidget *box)
{
    GtkWidget *expander = tio_ui_message(gtk_expander_new(_("Portable workspace and highlighting")),
        "i18n-label", "Portable workspace and highlighting");
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(card, 6);
    gtk_widget_add_css_class(card, "settings-card"); gtk_expander_set_child(GTK_EXPANDER(expander), card);
    portable_actions(app, card);
    GtkWidget *hl = app_action(card, N_("Highlight rules…"), G_CALLBACK(rules_open), app);
    gtk_widget_set_hexpand(hl, TRUE);
    append(box, expander);
}

void windows_workspace_rotation(Tab *tab, GtkWidget *box)
{
    GtkWidget *controls = tio_log_rotation_controls(&tab->config);
    append(box, controls);
    g_object_set_data(G_OBJECT(tab->page), "log-rotation-controls", controls);
    native_translate_widgets(controls);
}
void windows_workspace_shutdown(Tab *tab)
{
    GtkWidget *controls = g_object_get_data(G_OBJECT(tab->page), "log-rotation-controls");
    tio_log_rotation_controls_shutdown(controls);
    g_object_set_data(G_OBJECT(tab->page), "log-rotation-controls", NULL);
}
