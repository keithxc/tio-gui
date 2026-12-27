/* SPDX-License-Identifier: GPL-3.0-only */
#define _XOPEN_SOURCE 600
#define _DEFAULT_SOURCE
#include "native_console_private.h"
#include "serial_tools.h"
#include "command_deck_private.h"
#include "ui_adaptive_matrix.h"
#include <fcntl.h>
#include <unistd.h>
#include "ui_adaptive_fixture.h"

static void matrix_remove_directory(const char *directory)
{
    g_autoptr(GDir) dir = g_dir_open(directory, 0, NULL); g_assert_nonnull(dir);
    const char *name;
    while ((name = g_dir_read_name(dir))) {
        g_autofree char *path = g_build_filename(directory, name, NULL);
        /* Only direct regular files belong to these fixtures. Never recurse
         * through a path or symlink supplied by the application/user. */
        g_assert_false(g_file_test(path, G_FILE_TEST_IS_DIR));
        g_assert_cmpint(g_unlink(path), ==, 0);
    }
    g_clear_pointer(&dir, g_dir_close); g_assert_cmpint(g_rmdir(directory), ==, 0);
}
typedef struct { App app; Tab *tab; int master; char *directory; } MatrixWorkspace;

gpointer matrix_workspace_new(const char *locale, const char *theme)
{
    MatrixWorkspace *f = g_new0(MatrixWorkspace, 1); f->master = matrix_pty();
    f->directory = g_dir_make_tmp("tio-adaptive-native-XXXXXX", NULL); g_assert_nonnull(f->directory);
    f->app.tabs = g_ptr_array_new(); tio_settings_init(&f->app.settings);
    tio_native_console_replace(&f->app.settings.language, locale);
    tio_native_console_replace(&f->app.settings.theme, theme);
    f->app.settings.restore_tabs = FALSE;
    f->app.settings_path = g_build_filename(f->directory, "serial.ini", NULL);
    f->app.application = matrix_application();
    tio_native_console_activate(f->app.application, &f->app); matrix_mapped(GTK_WIDGET(f->app.window));
    matrix_update_reset(f->app.window);
    g_assert_cmpuint(f->app.tabs->len, ==, 1); f->tab = g_ptr_array_index(f->app.tabs, 0);
    tio_native_console_text(f->tab->device, ptsname(f->master));
    gtk_check_button_set_active(f->tab->reconnect, FALSE);
    gtk_check_button_set_active(f->tab->highlight_toggle, FALSE);
    matrix_click(GTK_WIDGET(f->tab->connect));
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (!f->tab->connected && g_get_monotonic_time() < deadline) matrix_spin(5);
    g_assert_true(f->tab->connected); g_assert_nonnull(f->tab->serial);
    const char *sample = matrix_banner;
    guint64 before = f->tab->rx; matrix_write(f->master, sample);
    deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while ((f->tab->rx < before + strlen(sample) ||
            !matrix_buffer_contains(tio_terminal_view(f->tab->terminal), "[board] diagnostics ready")) &&
            g_get_monotonic_time() < deadline) matrix_spin(5);
    g_assert_cmpuint(f->tab->rx, ==, before + strlen(sample));
    g_assert_true(matrix_buffer_contains(tio_terminal_view(f->tab->terminal), "[board] diagnostics ready"));
    g_assert_cmpstr(gtk_button_get_label(f->tab->connect), ==, _("Disconnect"));
    g_assert_cmpstr(f->app.settings.language, ==, locale); g_assert_cmpstr(f->app.settings.theme, ==, theme);
    matrix_mapped(GTK_WIDGET(tio_terminal_view(f->tab->terminal))); return f;
}
GtkWindow *matrix_workspace_window(gpointer workspace) { return ((MatrixWorkspace *)workspace)->app.window; }
GtkWidget *matrix_workspace_terminal(gpointer workspace)
{ return GTK_WIDGET(tio_terminal_view(((MatrixWorkspace *)workspace)->tab->terminal)); }

static void matrix_receive(gpointer workspace, const char *bytes)
{
    MatrixWorkspace *f = workspace;
    guint64 expected = f->tab->rx + strlen(bytes);
    matrix_write(f->master, bytes);
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (f->tab->rx < expected && g_get_monotonic_time() < deadline) matrix_spin(2);
    g_assert_cmpuint(f->tab->rx, ==, expected);
    g_assert_true(matrix_buffer_contains(tio_terminal_view(f->tab->terminal), "setpoint="));
}

void matrix_workspace_dialogs(gpointer workspace, MatrixInspect inspect, gpointer data)
{
    MatrixWorkspace *f = workspace; Tab *tab = f->tab; GtkWindow *window = f->app.window;
    g_assert_true(tab->connected);
    matrix_folded(window, inspect, data);
    matrix_inspect(GTK_WIDGET(window), "semantic-baseline", inspect, data);
    GtkWidget *normal = matrix_workspace_terminal(f);
    graphene_rect_t normal_bounds;
    g_assert_true(gtk_widget_compute_bounds(normal, GTK_WIDGET(window), &normal_bounds));
    g_autofree char *custom = matrix_w15_highlight_editor(window, &f->app.settings, inspect, data);
    /* Keep the normal native libvterm CRT selected throughout. A colored
     * alternative log page cannot satisfy this assertion or its photograph. */
    g_assert_false(gtk_check_button_get_active(tab->highlight_toggle));
    matrix_w15_receive_text(f->master, &tab->rx, tio_terminal_view(tab->terminal));
    matrix_w15_semantic_spans(tio_terminal_view(tab->terminal), custom, FALSE);
    matrix_inspect(GTK_WIDGET(window), "wave15-normal-semantic", inspect, data);
    matrix_w15_same_viewport(normal, window, &normal_bounds);
    gtk_check_button_set_active(tab->highlight_toggle, TRUE);
    inspect(GTK_WIDGET(tab->view), "connected-highlighted", data);
    tio_native_console_show_search(NULL, tab);
    matrix_inspect(GTK_WIDGET(window), "search-highlighted", inspect, data);
    tio_native_console_search_key(NULL, GDK_KEY_Escape, 0, 0, tab);
    gtk_check_button_set_active(tab->highlight_toggle, FALSE);
    GtkWidget *disclosure = matrix_find(tab->workspace.options, "Connection and logging", FALSE);
    g_assert_true(GTK_IS_EXPANDER(disclosure));
    gtk_expander_set_expanded(GTK_EXPANDER(disclosure), TRUE);
    GtkWidget *advanced = GTK_WIDGET(window);
    GtkWidget *profiles_menu = matrix_find(GTK_WIDGET(window), "Profiles", TRUE);
    matrix_w15_reveal(profiles_menu);
    GtkWidget *profiles = matrix_open_menu(profiles_menu);
    gtk_editable_set_text(GTK_EDITABLE(tab->profile), "W15 portable");
    matrix_click(matrix_w15_label(profiles, "Save"));
    g_assert_nonnull(tio_settings_find_profile(&f->app.settings, "W15 portable"));
    matrix_close_popup(profiles);
    const char *states[] = {"connection", "session", "serial-lines", "reconnect", "transfer", "recording"};
    g_autoptr(GtkSelectionModel) pages = gtk_stack_get_pages(tab->settings_stack);
    g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(pages)), ==, G_N_ELEMENTS(states));
    for (guint i = 0; i < G_N_ELEMENTS(states); ++i) {
        g_autoptr(GtkStackPage) page = g_list_model_get_item(G_LIST_MODEL(pages), i);
        gtk_stack_set_visible_child(tab->settings_stack, gtk_stack_page_get_child(page));
        g_autofree char *state = g_strdup_printf("advanced-%s", states[i]);
        matrix_inspect(advanced, state, inspect, data);
        if (!strcmp(states[i], "transfer"))
            matrix_transfer_modes(advanced, tab->transfer_protocol, inspect, data);
        if (!strcmp(states[i], "recording")) {
            matrix_w15_rotation(tab->page, advanced, &tab->config, inspect, data);
            GtkSpinButton *spins[] = {tab->capture_part_spin, tab->capture_time_spin,
                                     tab->capture_keep_spin, tab->capture_disk_spin};
            matrix_recording_controls(advanced, spins, inspect, data);
        }
    }
    gtk_stack_set_visible_child_name(tab->settings_stack, "connection"); gtk_expander_set_expanded(GTK_EXPANDER(disclosure), FALSE);
    gtk_window_set_default_size(tab->quick_window, gtk_widget_get_width(GTK_WIDGET(window)), gtk_widget_get_height(GTK_WIDGET(window)));
    tio_native_console_quick_edit(NULL, tab); g_assert_nonnull(tab->quick_window);
    matrix_inspect(GTK_WIDGET(tab->quick_window), "quick-send", inspect, data);
    gtk_widget_set_visible(GTK_WIDGET(tab->quick_window), FALSE); matrix_spin(70);
    tio_native_console_on_sequences_clicked(NULL, tab); g_assert_nonnull(tab->sequence_window);
    matrix_sequence(tab->sequence_window, window, inspect, data); matrix_close_popup(tab->sequence_window);
    tio_native_console_modbus_rtu(NULL, tab); g_assert_nonnull(tab->modbus_window);
    GtkWidget *modbus = matrix_transient(window, "modbus-view");
    matrix_modbus_modes(modbus, window, inspect, data); matrix_close_popup(modbus);
    gint64 release = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
    while (tab->bridge && g_get_monotonic_time() < release) matrix_spin(2);
    g_assert_null(tab->bridge);
    matrix_record_modbus(tab->page);
    tio_native_console_on_analyzer_clicked(NULL, tab); g_assert_nonnull(tab->analyzer_window);
    matrix_analyzer(tab->analyzer_window, window, inspect, data);
    guint64 tx_before = tab->tx;
    matrix_telemetry(tab->analyzer_window, window, &tab->capture, tab->log_model,
                     f->master, f->directory, f, matrix_receive, inspect, data);
    g_assert_cmpuint(tab->tx, ==, tx_before);
    matrix_plugin(tab->analyzer_window, window, inspect, data); matrix_close_popup(tab->analyzer_window);
    GtkWidget *settings = matrix_find(GTK_WIDGET(window), "Application settings", FALSE); g_assert_nonnull(settings);
    GListModel *windows = gtk_window_get_toplevels();
    GtkWindow *prefs = NULL;
    for (guint i = 0; i < g_list_model_get_n_items(windows); ++i) {
        g_autoptr(GtkWindow) candidate = g_list_model_get_item(windows, i);
        if (gtk_window_get_transient_for(candidate) == window &&
            !g_strcmp0(gtk_window_get_title(candidate), _("Settings"))) { prefs = candidate; break; }
    }
    g_assert_nonnull(prefs);
    gtk_window_set_default_size(prefs, gtk_widget_get_width(GTK_WIDGET(window)), gtk_widget_get_height(GTK_WIDGET(window)));
    matrix_click(settings);
    GtkWidget *preferences = GTK_WIDGET(prefs);
    g_assert_true(gtk_widget_get_visible(preferences));
    matrix_inspect(preferences, "preferences", inspect, data);
    tio_native_console_snapshot_settings(&f->app);
    matrix_w15_profiles(preferences, window, &f->app.settings, inspect, data);
    GtkWidget *about = matrix_find(preferences, "About", FALSE); g_assert_true(GTK_IS_LABEL(about));
    for (GtkWidget *p = gtk_widget_get_parent(about); p && p != preferences; p = gtk_widget_get_parent(p))
        if (GTK_IS_SCROLLED_WINDOW(p)) {
            GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p));
            gtk_adjustment_set_value(a, MAX(0.0, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a)));
        }
    /* Native About is a production preferences section, not a separate window. */
    matrix_inspect(preferences, "about", inspect, data); gtk_widget_set_visible(preferences, FALSE);
    matrix_tools(window, GTK_WIDGET(tab->title), "rename", inspect, data);
    matrix_deck(tab->page, window, inspect, data);
    matrix_updates(window, matrix_workspace_terminal(f), f->app.settings.language, inspect, data);
    g_assert_true(tab->connected); matrix_mapped(matrix_workspace_terminal(f));
}
void matrix_workspace_free(gpointer workspace)
{
    MatrixWorkspace *f = workspace; if (!f) return;
    tio_native_console_quit(&f->app);
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (f->app.tabs->len && g_get_monotonic_time() < deadline) matrix_spin(5);
    g_assert_cmpuint(f->app.tabs->len, ==, 0); g_assert_cmpint(close(f->master), ==, 0);
    g_object_unref(f->app.application); g_ptr_array_unref(f->app.tabs); tio_settings_clear(&f->app.settings);
    g_free(f->app.settings_path); matrix_remove_directory(f->directory); g_free(f->directory); g_free(f);
}
