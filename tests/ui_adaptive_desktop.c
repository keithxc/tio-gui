/* SPDX-License-Identifier: GPL-3.0-only */
#define _XOPEN_SOURCE 600
#define _DEFAULT_SOURCE
#include "desktop_internal.h"
#include "command_deck_private.h"
#include "ui_adaptive_matrix.h"
#include <fcntl.h>
#include <unistd.h>
#include "ui_adaptive_fixture.h"

typedef struct { GtkApplication *application; TioApp *app; TioTab *tab; int master; } MatrixWorkspace;

gpointer matrix_workspace_new(const char *locale, const char *theme)
{
    MatrixWorkspace *f = g_new0(MatrixWorkspace, 1); f->master = matrix_pty();
    f->application = matrix_application();
    /* The runner isolates XDG_CONFIG_HOME before GTK initialization. Exercise
     * the same settings reader and activation as the desktop executable. */
    g_assert_cmpstr(g_get_user_config_dir(), ==, g_getenv("TIO_MATRIX_ISOLATED_CONFIG"));
    TioSettings settings; tio_settings_init(&settings);
    g_free(settings.language); settings.language = g_strdup(locale);
    g_free(settings.theme); settings.theme = g_strdup(theme);
    settings.restore_tabs = FALSE; settings.advanced_expanded = FALSE;
    g_assert_true(tio_settings_save(&settings, NULL)); tio_settings_clear(&settings);
    g_assert_true(apply_language(locale));
    activate(f->application, NULL);
    GtkWidget *window = g_object_get_data(G_OBJECT(f->application), "tio-gui-window"); g_assert_true(GTK_IS_WINDOW(window));
    f->app = g_object_get_data(G_OBJECT(window), "tio-gui"); g_assert_nonnull(f->app);
    g_assert_cmpuint(f->app->tabs->len, ==, 1); f->tab = f->app->active; g_assert_nonnull(f->tab);
    matrix_mapped(window);
    matrix_update_reset(GTK_WINDOW(window));
    /* Append the owned PTY to the application's actual model, as its real CLI
     * device argument does. Every transport/control below is production. */
    GtkStringList *devices = GTK_STRING_LIST(gtk_drop_down_get_model(f->tab->device_dropdown));
    gtk_string_list_append(devices, ptsname(f->master));
    gtk_drop_down_set_selected(f->tab->device_dropdown, g_list_model_get_n_items(G_LIST_MODEL(devices)) - 1);
    gtk_check_button_set_active(f->tab->reconnect_check, FALSE);
    gtk_check_button_set_active(f->tab->highlight_toggle, FALSE);
    matrix_click(GTK_WIDGET(f->tab->connect_button));
    gint64 deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while ((!f->tab->observed_connected || !f->tab->raw) && g_get_monotonic_time() < deadline) matrix_spin(5);
    g_assert_true(f->tab->observed_connected); g_assert_nonnull(f->tab->raw); g_assert_cmpint(f->tab->child_pid, >, 0);
    const char *sample = matrix_banner;
    guint64 before = f->tab->rx_bytes; matrix_write(f->master, sample);
    gboolean terminal_received = FALSE;
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        g_autofree char *text = vte_terminal_get_text(f->tab->terminal, NULL, NULL, NULL);
        terminal_received = text && strstr(text, "[board] diagnostics ready");
        if (terminal_received && f->tab->rx_bytes >= before + strlen(sample)) break;
        matrix_spin(5);
    } while (g_get_monotonic_time() < deadline);
    g_assert_true(terminal_received); g_assert_cmpuint(f->tab->rx_bytes, ==, before + strlen(sample));
    /* The raw tap also populated the real analyzer/highlight data model. */
    g_assert_true(matrix_buffer_contains(f->tab->highlight_view, "[board] diagnostics ready"));
    g_assert_true(gtk_widget_has_css_class(GTK_WIDGET(f->tab->connect_button), "is-connected"));
    g_assert_cmpstr(f->app->settings.language, ==, locale); g_assert_cmpstr(f->app->settings.theme, ==, theme);
    matrix_mapped(GTK_WIDGET(f->tab->terminal)); return f;
}
GtkWindow *matrix_workspace_window(gpointer workspace) { return GTK_WINDOW(((MatrixWorkspace *)workspace)->app->window); }
GtkWidget *matrix_workspace_terminal(gpointer workspace) { return GTK_WIDGET(((MatrixWorkspace *)workspace)->tab->terminal); }

static void matrix_receive(gpointer workspace, const char *bytes)
{
    MatrixWorkspace *f = workspace;
    guint64 expected = f->tab->rx_bytes + strlen(bytes);
    matrix_write(f->master, bytes);
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    gboolean received = FALSE;
    do {
        g_autofree char *text = vte_terminal_get_text(f->tab->terminal, NULL, NULL, NULL);
        received = text && strstr(text, "setpoint=");
        if (received && f->tab->rx_bytes >= expected) break;
        matrix_spin(2);
    } while (g_get_monotonic_time() < deadline);
    g_assert_true(received); g_assert_cmpuint(f->tab->rx_bytes, ==, expected);
    g_assert_true(matrix_buffer_contains(f->tab->highlight_view, "setpoint="));
}

void matrix_workspace_dialogs(gpointer workspace, MatrixInspect inspect, gpointer data)
{
    MatrixWorkspace *f = workspace; TioTab *tab = f->tab; GtkWindow *window = GTK_WINDOW(f->app->window);
    g_assert_true(tab->observed_connected);
    matrix_folded(window, inspect, data);
    matrix_inspect(GTK_WIDGET(window), "semantic-baseline", inspect, data);
    graphene_rect_t normal_bounds;
    g_assert_true(gtk_widget_compute_bounds(GTK_WIDGET(tab->terminal), GTK_WIDGET(window), &normal_bounds));
    g_autofree char *custom = matrix_w15_highlight_editor(window, &f->app->settings, inspect, data);
    g_assert_false(gtk_check_button_get_active(tab->highlight_toggle));
    g_autofree char *vte_before = vte_terminal_get_text(tab->terminal, NULL, NULL, NULL);
    guint previous_lines = matrix_w15_occurrences(vte_before, "semantic-complete");
    matrix_w15_receive_text(f->master, &tab->rx_bytes, tab->highlight_view);
    guint received_lines = 0;
    const gint64 semantic_deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        g_autofree char *text = vte_terminal_get_text(tab->terminal, NULL, NULL, NULL);
        received_lines = matrix_w15_occurrences(text, "semantic-complete");
        if (received_lines > previous_lines) break;
        matrix_spin(5);
    } while (g_get_monotonic_time() < semantic_deadline);
    g_assert_cmpuint(received_lines, ==, previous_lines + 1);
    /* VTE keeps its transport terminal. Its production semantic page uses
     * GtkTextBuffer spans; verify those while proving the normal VTE viewport
     * survives the editor and page switch with exactly its previous bounds. */
    matrix_w15_semantic_spans(tab->highlight_view, custom, TRUE);
    matrix_inspect(GTK_WIDGET(window), "semantic-normal-restored", inspect, data);
    matrix_w15_same_viewport(GTK_WIDGET(tab->terminal), window, &normal_bounds);
    gtk_check_button_set_active(tab->highlight_toggle, TRUE);
    matrix_inspect(GTK_WIDGET(window), "wave15-vte-semantic", inspect, data);
    inspect(GTK_WIDGET(tab->highlight_view), "connected-highlighted", data);
    gtk_search_bar_set_search_mode(tab->search_bar, TRUE);
    matrix_inspect(GTK_WIDGET(window), "search-highlighted", inspect, data);
    gtk_search_bar_set_search_mode(tab->search_bar, FALSE);
    gtk_check_button_set_active(tab->highlight_toggle, FALSE);
    matrix_inspect(GTK_WIDGET(window), "semantic-normal-restored", inspect, data);
    matrix_w15_same_viewport(GTK_WIDGET(tab->terminal), window, &normal_bounds);
    GtkWidget *disclosure = tab->session_settings_expander; g_assert_nonnull(disclosure);
    GtkWidget *advanced;
    if (GTK_IS_MENU_BUTTON(disclosure)) advanced = matrix_open_menu(disclosure);
    else {
        g_assert_true(GTK_IS_EXPANDER(disclosure));
        gtk_expander_set_expanded(GTK_EXPANDER(disclosure), TRUE); advanced = GTK_WIDGET(window);
    }
    matrix_inspect(advanced, "advanced-connection-session", inspect, data);
    const char *ids[] = {"Serial lines / RS-485", "Reconnect strategy", "File transfer", "Recording / safe rotation"};
    const char *states[] = {"serial-lines", "reconnect", "transfer", "recording"};
    for (guint i = 0; i < G_N_ELEMENTS(ids); ++i) {
        GtkWidget *section = matrix_find(advanced, ids[i], FALSE); g_assert_true(GTK_IS_EXPANDER(section));
        gtk_expander_set_expanded(GTK_EXPANDER(section), TRUE);
        g_autofree char *state = g_strdup_printf("advanced-%s", states[i]);
        matrix_inspect(advanced, state, inspect, data);
        if (!strcmp(states[i], "transfer"))
            matrix_transfer_modes(advanced, tab->transfer_protocol, inspect, data);
        if (!strcmp(states[i], "recording")) {
            matrix_w15_rotation(tab->content, advanced, &tab->config, inspect, data);
            GtkSpinButton *spins[] = {tab->capture_part_spin, tab->capture_time_spin,
                                     tab->capture_keep_spin, tab->capture_disk_spin};
            matrix_recording_controls(advanced, spins, inspect, data);
        }
        gtk_expander_set_expanded(GTK_EXPANDER(section), FALSE);
    }
    if (GTK_IS_MENU_BUTTON(disclosure)) matrix_close_popup(advanced);
    else gtk_expander_set_expanded(GTK_EXPANDER(disclosure), FALSE);
    on_customize_quick_buttons(NULL, tab); g_assert_nonnull(tab->quick_window);
    matrix_dialog(tab->quick_window, window, "quick-send", inspect, data); matrix_close_popup(tab->quick_window);
    on_sequences_clicked(NULL, tab); g_assert_nonnull(tab->sequence_window);
    matrix_sequence(tab->sequence_window, window, inspect, data); matrix_close_popup(tab->sequence_window);
    on_modbus_rtu(NULL, tab); GtkWidget *modbus = matrix_transient(window, "modbus-view");
    matrix_modbus_modes(modbus, window, inspect, data); matrix_close_popup(modbus);
    matrix_record_modbus(tab->content);
    on_analyzer_clicked(NULL, tab); g_assert_nonnull(tab->analyzer_window);
    matrix_analyzer(tab->analyzer_window, window, inspect, data);
    matrix_telemetry(tab->analyzer_window, window, &tab->capture, tab->log_model,
                     f->master, g_get_user_config_dir(), f, matrix_receive, inspect, data);
    matrix_plugin(tab->analyzer_window, window, inspect, data); matrix_close_popup(tab->analyzer_window);
    if (!tio_settings_find_profile(&f->app->settings, "W15 portable")) {
        /* Save through the real localized profile action before exporting it. */
        if (GTK_IS_EXPANDER(disclosure)) gtk_expander_set_expanded(GTK_EXPANDER(disclosure), TRUE);
        matrix_w15_reveal(GTK_WIDGET(tab->profile_button));
        GtkWidget *profiles = matrix_open_menu(GTK_WIDGET(tab->profile_button));
        matrix_click(matrix_w15_label(profiles, "Save as new profile…"));
        matrix_close_popup(profiles);
        GtkWidget *dialog = matrix_transient(window, "profile-dialog");
        GtkWidget *entry = matrix_w15_type(dialog, GTK_TYPE_ENTRY);
        g_assert_true(GTK_IS_ENTRY(entry));
        g_assert_cmpstr(gtk_entry_get_placeholder_text(GTK_ENTRY(entry)), ==, _("Profile name"));
        gtk_editable_set_text(GTK_EDITABLE(entry), "W15 portable");
        matrix_click(matrix_w15_label(dialog, "Save"));
        g_assert_nonnull(tio_settings_find_profile(&f->app->settings, "W15 portable"));
        if (GTK_IS_EXPANDER(disclosure)) gtk_expander_set_expanded(GTK_EXPANDER(disclosure), FALSE);
    }
    GtkWidget *preferences = matrix_open_menu(GTK_WIDGET(f->app->settings_button));
    matrix_inspect(preferences, "preferences", inspect, data);
    capture_all_settings(tab);
    capture_session_config(tab, &tab->config);
    tio_settings_clear_tabs(&f->app->settings);
    tio_settings_add_tab(&f->app->settings, &tab->config);
    matrix_w15_profiles(preferences, window, &f->app->settings, inspect, data);
    matrix_close_popup(preferences);
    on_about_clicked(NULL, f->app); GtkWidget *about = matrix_transient(window, "diagnostic-buffer");
    matrix_dialog(about, window, "about", inspect, data);
    /* About owns a bounded asynchronous tio --version query. Drain it before
     * destroying the dialog or returning to the driver. */
    GtkTextBuffer *diagnostics = g_object_get_data(G_OBJECT(about), "diagnostic-buffer");
    gint64 deadline = g_get_monotonic_time() + 7 * G_TIME_SPAN_SECOND;
    gboolean pending;
    do {
        GtkTextIter a, b; gtk_text_buffer_get_bounds(diagnostics, &a, &b);
        g_autofree char *text = gtk_text_buffer_get_text(diagnostics, &a, &b, FALSE);
        pending = strstr(text, _("Checking tio version…")) != NULL;
        if (pending) matrix_spin(5);
    } while (pending && g_get_monotonic_time() < deadline);
    g_assert_false(pending); matrix_close_popup(about);
    matrix_tools(window, GTK_WIDGET(tab->tab_label), "rename-tab", inspect, data);
    on_profile_save_clicked(NULL, tab);
    GtkWidget *profile = matrix_transient(window, "profile-dialog");
    matrix_dialog(profile, window, "profile-name", inspect, data); matrix_close_popup(profile);
    matrix_deck(tab->content, window, inspect, data);
    matrix_updates(window, matrix_workspace_terminal(f), f->app->settings.language, inspect, data);
    g_assert_true(tab->observed_connected); matrix_mapped(GTK_WIDGET(tab->terminal));
}
void matrix_workspace_free(gpointer workspace)
{
    MatrixWorkspace *f = workspace; if (!f) return;
    disconnect_tio(f->tab);
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while ((f->tab->spawn_pending || f->tab->child_pid > 0) && g_get_monotonic_time() < deadline) matrix_spin(5);
    g_assert_false(f->tab->spawn_pending); g_assert_cmpint(f->tab->child_pid, <=, 0);
    GtkWindow *window = GTK_WINDOW(f->app->window);
    /* Destroy directly after the owned child exits: close-request persists the
     * workspace, and must never address the user's configuration store. */
    gtk_window_destroy(window); matrix_spin(30);
    g_object_unref(f->application); g_assert_cmpint(close(f->master), ==, 0);
    g_free(f);
}
