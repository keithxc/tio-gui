/* SPDX-License-Identifier: GPL-3.0-only */
#include "workspace_profile_ui.h"
#include "settings_internal.h"
#include "quick_preset_io.h"
#include "ui_adaptive_controls.h"
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#else
#include "ui_language.h"
#endif

typedef struct {
    GtkWindow *window;
    GtkDropDown *mode;
    GtkLabel *summary, *error;
    GtkWidget *commit;
    gboolean valid[2];
    TioSettings *current, merge, replace;
    gchar *summaries[2], *baseline;
    TioWorkspaceApply apply;
    gpointer data;
} Preview;
static void preview_free(gpointer data)
{
    Preview *p = data; tio_settings_clear(&p->merge); tio_settings_clear(&p->replace);
    g_free(p->summaries[0]); g_free(p->summaries[1]); g_free(p->baseline); g_free(p);
}
static void preview_mode(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)object; (void)spec; Preview *p = data;
    guint mode = gtk_drop_down_get_selected(p->mode) == 1;
    gtk_label_set_text(p->summary, p->summaries[mode]);
    gtk_widget_set_sensitive(p->commit, p->valid[mode]);
    gtk_label_set_text(p->error, "");
}
static void preview_apply(GtkButton *button, gpointer data)
{
    (void)button; Preview *p = data; g_autoptr(GError) error = NULL;
    g_autofree gchar *now = tio_settings_serialize(p->current, NULL, &error);
    if (!now || g_strcmp0(now, p->baseline)) {
        gtk_label_set_text(p->error, error ? error->message : _("Settings changed. Close this preview and import again.")); return;
    }
    guint mode = gtk_drop_down_get_selected(p->mode) == 1;
    if (!p->valid[mode]) return;
    const TioSettings *candidate = mode ? &p->replace : &p->merge;
    if (!p->apply || !p->apply(candidate, p->data, &error)) {
        gtk_label_set_text(p->error, error ? error->message : _("Import failed; current settings were kept.")); return;
    }
    gtk_window_destroy(p->window);
}
GtkWindow *tio_workspace_profile_preview(GtkWindow *parent, TioSettings *current,
    const char *json, gsize length, TioWorkspaceApply apply, gpointer data, GError **error)
{
    TioSettings incoming; tio_settings_init(&incoming);
    if (!tio_workspace_profile_decode(&incoming, json, length, error)) { tio_settings_clear(&incoming); return NULL; }
    Preview *p = g_new0(Preview, 1); p->current = current; p->apply = apply; p->data = data;
    tio_settings_init(&p->merge); tio_settings_init(&p->replace);
    p->baseline = tio_settings_serialize(current, NULL, error);
    if (!p->baseline) { tio_settings_clear(&incoming); preview_free(p); return NULL; }
    for (guint i = 0; i < 2; ++i) {
        g_autoptr(GError) candidate_error = NULL;
        p->valid[i] = tio_workspace_profile_prepare(i ? &p->replace : &p->merge, current,
            &incoming, i != 0, &p->summaries[i], &candidate_error);
        if (!p->valid[i]) p->summaries[i] = g_strdup_printf(_("This option is unavailable: %s"),
            candidate_error ? candidate_error->message : _("Validation failed"));
    }
    if (!p->valid[0] && !p->valid[1]) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, p->summaries[1]);
        tio_settings_clear(&incoming); preview_free(p); return NULL;
    }
    g_autoptr(GString) description = g_string_new(NULL);
    g_string_append_printf(description, _("Schema 1 · %u sessions · %u profiles · %u sequences"),
        incoming.tab_configs->len, incoming.profiles->len, incoming.sequences->len);
    g_string_append_printf(description, _("\nDefaults: %s baud · %s/%s/%s · flow %s · ending %s"),
        incoming.defaults.baud, incoming.defaults.data_bits, _(incoming.defaults.parity),
        incoming.defaults.stop_bits, _(incoming.defaults.flow), _(incoming.defaults.line_ending));
    g_string_append_printf(description, _("\nTimed send: %u ms · count %u (0 unlimited)\nLog rotation: %u MiB / %u seconds · retain %u (0 unlimited)"),
        incoming.defaults.timed_interval_ms, incoming.defaults.timed_count, incoming.defaults.log_rotate_mb,
        incoming.defaults.log_rotate_seconds, incoming.defaults.log_keep_files);
    for (guint i = 0; i < incoming.tab_configs->len; ++i) {
        TioSessionConfig *session = incoming.tab_configs->pdata[i];
        g_string_append_printf(description, _("\nSession %u: %s · %s baud · %u Quick Command groups · timed %u ms × %u"),
            i + 1, session->tab_name, session->baud, session->quick_groups->len, session->timed_interval_ms, session->timed_count);
    }
    for (guint i = 0; i < 2; ++i) {
        gchar *detail = g_strdup_printf("%s\n\n%s", description->str, p->summaries[i]);
        g_free(p->summaries[i]); p->summaries[i] = detail;
    }
    tio_settings_clear(&incoming);
    p->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(p->window, _("Import portable workspace"));
    gtk_window_set_transient_for(p->window, parent); gtk_window_set_modal(p->window, TRUE);
    gtk_window_set_destroy_with_parent(p->window, TRUE); gtk_window_set_default_size(p->window, 500, 420);
    g_object_set_data_full(G_OBJECT(p->window), "workspace-profile-preview", p, preview_free);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 16); gtk_widget_set_margin_end(box, 16);
    gtk_widget_set_margin_top(box, 16); gtk_widget_set_margin_bottom(box, 16);
    gtk_window_set_child(p->window, box);
    GtkWidget *label = gtk_label_new(_("Review validated portable workspace before applying")); tio_adaptive_label_configure(GTK_LABEL(label));
    gtk_label_set_xalign(GTK_LABEL(label), 0); gtk_box_append(GTK_BOX(box), label);
    const char *modes[] = {_("Merge — keep existing names"), _("Replace portable settings"), NULL};
    p->mode = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(modes));
    tio_adaptive_dropdown_configure(p->mode, FALSE); gtk_box_append(GTK_BOX(box), GTK_WIDGET(p->mode));
    GtkWidget *scroll = gtk_scrolled_window_new(); gtk_widget_set_vexpand(scroll, TRUE);
    gtk_widget_add_css_class(scroll, "tio-well-frame");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    p->summary = GTK_LABEL(gtk_label_new(p->summaries[0])); tio_adaptive_label_configure(p->summary);
    gtk_widget_set_name(GTK_WIDGET(p->summary), "workspace-profile-summary");
    gtk_widget_set_margin_start(GTK_WIDGET(p->summary), 10); gtk_widget_set_margin_end(GTK_WIDGET(p->summary), 10);
    gtk_widget_set_margin_top(GTK_WIDGET(p->summary), 8); gtk_widget_set_margin_bottom(GTK_WIDGET(p->summary), 8);
    gtk_label_set_selectable(p->summary, TRUE); gtk_label_set_xalign(p->summary, 0); gtk_label_set_yalign(p->summary, 0);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(p->summary)); gtk_box_append(GTK_BOX(box), scroll);
    p->error = GTK_LABEL(gtk_label_new("")); tio_adaptive_label_configure(p->error); gtk_widget_add_css_class(GTK_WIDGET(p->error), "error");
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(p->error));
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8); gtk_widget_set_halign(actions, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label(_("Cancel")), *commit = gtk_button_new_with_label(_("Apply import"));
    p->commit = commit; gtk_widget_set_sensitive(commit, p->valid[0]);
    gtk_widget_add_css_class(commit, "suggested-action"); gtk_box_append(GTK_BOX(actions), cancel);
    gtk_box_append(GTK_BOX(actions), commit); gtk_box_append(GTK_BOX(box), actions);
    g_signal_connect(p->mode, "notify::selected", G_CALLBACK(preview_mode), p);
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy), p->window);
    g_signal_connect(commit, "clicked", G_CALLBACK(preview_apply), p);
    tio_adaptive_window_clamp_min(p->window); gtk_window_present(p->window); return p->window;
}

typedef struct { GtkWindow *parent; TioSettings *current; TioWorkspaceApply apply; gpointer data; gboolean exporting; } Choice;
static void choice_free(Choice *choice) { g_object_unref(choice->parent); g_free(choice); }
static void choice_error(Choice *choice, const GError *error)
{
    g_autoptr(GtkAlertDialog) dialog = gtk_alert_dialog_new("%s", error ? error->message : _("Choose a local file"));
    gtk_alert_dialog_show(dialog, choice->parent);
}
static void profile_read(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; Choice *choice = data; g_autoptr(GError) error = NULL;
    g_autoptr(GBytes) bytes = tio_quick_preset_read_finish(result, &error);
    if (bytes && gtk_widget_get_visible(GTK_WIDGET(choice->parent))) {
        gsize size; const char *text = g_bytes_get_data(bytes, &size);
        tio_workspace_profile_preview(choice->parent, choice->current, text, size, choice->apply, choice->data, &error);
    }
    if (error && gtk_widget_get_visible(GTK_WIDGET(choice->parent))) choice_error(choice, error);
    choice_free(choice);
}
static void profile_written(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; Choice *choice = data; g_autoptr(GError) error = NULL;
    if (!tio_quick_preset_write_finish(result, &error) && gtk_widget_get_visible(GTK_WIDGET(choice->parent))) choice_error(choice, error);
    choice_free(choice);
}
static void profile_chosen(GObject *source, GAsyncResult *result, gpointer data)
{
    Choice *choice = data; g_autoptr(GError) error = NULL;
    g_autoptr(GFile) file = choice->exporting ? gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error)
        : gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    if (!gtk_widget_get_visible(GTK_WIDGET(choice->parent))) { choice_free(choice); return; }
    if (!file) {
        if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED)) choice_error(choice, error);
        choice_free(choice); return;
    }
    g_autofree gchar *path = g_file_get_path(file);
    if (!path) { choice_error(choice, NULL); choice_free(choice); return; }
    if (!choice->exporting) {
        tio_quick_preset_read_bounded(file, TIO_WORKSPACE_PROFILE_BYTES, NULL, profile_read, choice); return;
    }
    g_autofree gchar *text = tio_workspace_profile_encode(choice->current, &error);
    if (!text) { choice_error(choice, error); choice_free(choice); return; }
    g_autoptr(GBytes) bytes = g_bytes_new(text, strlen(text));
    tio_quick_preset_write_bounded(file, bytes, TIO_WORKSPACE_PROFILE_BYTES, NULL, profile_written, choice);
}
void tio_workspace_profile_choose(GtkWindow *parent, TioSettings *current,
    gboolean exporting, TioWorkspaceApply apply, gpointer data)
{
    Choice *choice = g_new0(Choice, 1); choice->parent = g_object_ref(parent); choice->current = current;
    choice->apply = apply; choice->data = data; choice->exporting = exporting;
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dialog, exporting ? _("Export portable workspace") : _("Import portable workspace"));
    GtkFileFilter *filter = gtk_file_filter_new(); gtk_file_filter_set_name(filter, _("Portable workspace (*.json)"));
    gtk_file_filter_add_pattern(filter, "*.json");
    GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER); g_list_store_append(filters, filter);
    gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters)); g_object_unref(filters); g_object_unref(filter);
    if (exporting) {
        gtk_file_dialog_set_initial_name(dialog, "tio-gui-workspace.json");
        gtk_file_dialog_save(dialog, parent, NULL, profile_chosen, choice);
    } else gtk_file_dialog_open(dialog, parent, NULL, profile_chosen, choice);
}
