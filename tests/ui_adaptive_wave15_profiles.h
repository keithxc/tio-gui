/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "workspace_profile_ui.h"

static void matrix_w15_portable_serial(JsonObject *serial)
{
    g_assert_nonnull(serial);
    const char *local[] = {"device", "device_id", "log_directory", "log_file", "tab_name",
                           "exclude_devices", "exclude_drivers", "exclude_tids"};
    for (guint i = 0; i < G_N_ELEMENTS(local); ++i)
        g_assert_false(json_object_has_member(serial, local[i]));
    g_assert_true(json_object_has_member(serial, "log_rotate_mb"));
    g_assert_true(json_object_has_member(serial, "log_rotate_seconds"));
    g_assert_true(json_object_has_member(serial, "log_keep_files"));
}

static void matrix_w15_profiles(GtkWidget *preferences, GtkWindow *window, TioSettings *settings,
                                MatrixInspect inspect, gpointer data)
{
    GtkWidget *export = matrix_w15_label(preferences, "Export workspace JSON…");
    GtkWidget *import = matrix_w15_label(preferences, "Import workspace JSON…");
    GtkWidget *actions[] = {export, import};
    for (guint i = 0; i < G_N_ELEMENTS(actions); ++i) {
        g_assert_true(GTK_IS_BUTTON(actions[i]));
        g_assert_true(gtk_widget_get_sensitive(actions[i]));
        g_assert_true(g_signal_has_handler_pending(actions[i], g_signal_lookup("clicked", GTK_TYPE_BUTTON), 0, TRUE));
        matrix_w15_reveal(actions[i]);
    }
    matrix_inspect(preferences, "wave15-profile-settings", inspect, data);
    /* The real profile is saved by the backend's shipping Save action. Export
     * and decode use the exact codec called by the native chooser callbacks. */
    g_assert_nonnull(tio_settings_find_profile(settings, "W15 portable"));
    g_autoptr(GError) error = NULL;
    g_autofree char *json = tio_workspace_profile_encode(settings, &error);
    g_assert_no_error(error); g_assert_nonnull(json);
    g_autoptr(JsonParser) parser = json_parser_new();
    g_assert_true(json_parser_load_from_data(parser, json, -1, &error)); g_assert_no_error(error);
    JsonObject *root = json_node_get_object(json_parser_get_root(parser));
    g_assert_cmpint(json_object_get_int_member(root, "schema_version"), ==, 1);
    g_assert_false(json_object_has_member(root, "history"));
    g_assert_false(json_object_has_member(root, "tab_configs"));
    g_assert_false(json_object_has_member(root, "theme"));
    g_assert_false(json_object_has_member(root, "language"));
    matrix_w15_portable_serial(json_object_get_object_member(root, "defaults"));
    JsonArray *profiles = json_object_get_array_member(root, "profiles");
    g_assert_cmpuint(json_array_get_length(profiles), ==, settings->profiles->len);
    for (guint i = 0; i < json_array_get_length(profiles); ++i)
        matrix_w15_portable_serial(json_object_get_object_member(json_array_get_object_element(profiles, i), "serial"));
    JsonArray *sessions = json_object_get_array_member(root, "sessions");
    g_assert_cmpuint(json_array_get_length(sessions), ==, settings->tab_configs->len);
    g_assert_cmpuint(json_array_get_length(sessions), >, 0);
    for (guint i = 0; i < json_array_get_length(sessions); ++i)
        matrix_w15_portable_serial(json_object_get_object_member(json_array_get_object_element(sessions, i), "serial"));
    TioSettings decoded; tio_settings_init(&decoded);
    g_assert_true(tio_workspace_profile_decode(&decoded, json, strlen(json), &error)); g_assert_no_error(error);
    g_assert_nonnull(tio_settings_find_profile(&decoded, "W15 portable"));
    g_assert_cmpuint(decoded.tab_configs->len, ==, settings->tab_configs->len);
    g_assert_cmpstr(decoded.highlight_rules, ==, settings->highlight_rules);
    tio_settings_clear(&decoded);
    g_autofree char *device = g_strdup(settings->defaults.device);
    g_autofree char *theme = g_strdup(settings->theme), *language = g_strdup(settings->language);
    guint history = settings->history->len;
    /* Prepare the production preview directly, as the file read completion
     * does. Cancel exercises the real handler; no apply callback is replaced
     * with a mock and the connected PTY session remains alive. */
    GtkWindow *preview = tio_workspace_profile_preview(window, settings, json, strlen(json), NULL, NULL, &error);
    g_assert_no_error(error); g_assert_true(GTK_IS_WINDOW(preview));
    g_assert_nonnull(g_object_get_data(G_OBJECT(preview), "workspace-profile-preview"));
    g_assert_true(gtk_window_get_modal(preview));
    g_assert_true(gtk_window_get_transient_for(preview) == window);
    g_assert_cmpstr(gtk_window_get_title(preview), ==, _("Import portable workspace"));
    GtkWidget *dialog = GTK_WIDGET(preview);
    matrix_w15_label(dialog, "Review validated portable workspace before applying");
    GtkDropDown *mode = GTK_DROP_DOWN(matrix_w15_type(dialog, GTK_TYPE_DROP_DOWN));
    GtkLabel *summary = GTK_LABEL(matrix_find(dialog, "workspace-profile-summary", FALSE));
    g_assert_true(GTK_IS_LABEL(summary)); g_assert_true(gtk_label_get_selectable(summary));
    g_autofree char *counts = g_strdup_printf(_("Schema 1 · %u sessions · %u profiles · %u sequences"),
        settings->tab_configs->len, settings->profiles->len, settings->sequences->len);
    GtkWidget *apply = matrix_w15_label(dialog, "Apply import");
    GtkWidget *cancel = matrix_w15_label(dialog, "Cancel");
    g_assert_true(gtk_widget_get_sensitive(apply));
    matrix_w15_choice(mode, 0, _("Merge — keep existing names"));
    g_assert_true(g_str_has_prefix(gtk_label_get_text(summary), counts));
    g_assert_nonnull(strstr(gtk_label_get_text(summary), "W15 portable"));
    g_autofree char *merge_summary = g_strdup(gtk_label_get_text(summary));
    matrix_dialog(dialog, window, "wave15-profile-import-preview", inspect, data);
    matrix_w15_choice(mode, 1, _("Replace portable settings"));
    g_assert_true(gtk_widget_get_sensitive(apply));
    g_assert_true(g_str_has_prefix(gtk_label_get_text(summary), counts));
    g_assert_cmpstr(gtk_label_get_text(summary), !=, merge_summary);
    matrix_w15_reveal(cancel);
    matrix_dialog(dialog, window, "wave15-profile-import-replace", inspect, data);
    matrix_click(cancel);
    g_autofree char *unchanged = tio_workspace_profile_encode(settings, &error);
    g_assert_no_error(error); g_assert_cmpstr(unchanged, ==, json);
    g_assert_cmpstr(settings->defaults.device, ==, device);
    g_assert_cmpstr(settings->theme, ==, theme); g_assert_cmpstr(settings->language, ==, language);
    g_assert_cmpuint(settings->history->len, ==, history);
    /* Unsupported schema must fail before any preview window is constructed. */
    GtkWindow *invalid = tio_workspace_profile_preview(window, settings, "{\"schema_version\":99}", 21,
                                                       NULL, NULL, &error);
    g_assert_null(invalid); g_assert_nonnull(error);
}
