/* Windows frontend retained from v0.3.7; macOS tools are in serial_main.c. */
/* SPDX-License-Identifier: GPL-3.0-only */
#include "windows_console_private.h"
#include "log_io_ui.h"
#include "windows_console_runtime.h"
#include "native_i18n.h"
#include "release_ui.h"
#include "windows_console_session.h"
#include "windows_console_input.h"
#include "windows_console_tabs.h"
#include "win_bench.h"
#ifdef __APPLE__
#include <mach-o/dyld.h>
#elif defined(G_OS_WIN32)
#include <windows.h>
#endif

static void add_clicked(GtkButton *b, gpointer data) { (void)b; App *app = data; windows_console_new_tab(app, &app->settings.defaults); }
static void quit_log_error_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWindow) window = data;
    int response = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL);
    g_object_set_data(G_OBJECT(window), "quit-log-error-pending", NULL);
    if (response >= 0) g_object_set_data(G_OBJECT(window), "quit-log-error-acknowledged", GINT_TO_POINTER(1));
}
static gboolean finish_quit(gpointer data)
{
    App *app = data;
    gboolean log_error = FALSE;
    guint64 dropped = 0;
    gboolean io_error = FALSE;
    for (guint i = 0; i < app->tabs->len; i++) {
        Tab *tab = g_ptr_array_index(app->tabs, i);
        if (tab->log_closing || win_bench_pending(tab) || g_object_get_data(G_OBJECT(tab->page), "close-log-error-pending")) return G_SOURCE_CONTINUE;
        if (tab->log_error && !g_object_get_data(G_OBJECT(tab->page), "log-error-acknowledged")) {
            log_error = TRUE;
            io_error |= tab->log_io_error;
            dropped += MIN(tab->log_dropped, G_MAXUINT64 - dropped);
        }
    }
    if (log_error && !g_object_get_data(G_OBJECT(app->window), "quit-log-error-acknowledged")) {
        if (!g_object_get_data(G_OBJECT(app->window), "quit-log-error-pending")) {
            g_object_set_data(G_OBJECT(app->window), "quit-log-error-pending", GINT_TO_POINTER(1));
            g_autofree gchar *message = tio_log_error_text(dropped, io_error);
            GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", message);
            const char *buttons[] = {_("Close"), NULL};
            gtk_alert_dialog_set_buttons(dialog, buttons); gtk_alert_dialog_set_cancel_button(dialog, 0);
            gtk_alert_dialog_choose(dialog, app->window, NULL, quit_log_error_done, g_object_ref(app->window)); g_object_unref(dialog);
        }
        return G_SOURCE_CONTINUE;
    }
    for (guint i = 0; i < app->tabs->len; i++) windows_console_tab_free(g_ptr_array_index(app->tabs, i));
    g_ptr_array_set_size(app->tabs, 0);
    g_object_set_data(G_OBJECT(app->window), "tio-gui", NULL); gtk_window_destroy(app->window);
    return G_SOURCE_REMOVE;
}
static void quit(App *app)
{
    if (app->closing) return;
    g_autoptr(GError) error = NULL;
    if (!windows_console_save(app, &error)) {
        GtkAlertDialog *dialog = gtk_alert_dialog_new(_("Could not save settings: %s"), error->message); gtk_alert_dialog_show(dialog, app->window); g_object_unref(dialog); return;
    }
    app->closing = TRUE; gtk_widget_set_sensitive(GTK_WIDGET(app->notebook), FALSE);
    g_clear_handle_id(&app->system_theme_timer, g_source_remove);
    for (guint i = 0; i < app->tabs->len; i++) {
        Tab *tab = g_ptr_array_index(app->tabs, i);
        tab->closing = TRUE; windows_console_stop_tab(tab);
    }
    if (finish_quit(app) == G_SOURCE_CONTINUE) g_timeout_add(30, finish_quit, app);
}
static void quit_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWindow) window = data; App *app = g_object_get_data(G_OBJECT(window), "tio-gui");
    g_object_set_data(G_OBJECT(window), "quit-confirm-pending", NULL);
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL) == 1 && app && !app->closing) quit(app);
}
static gboolean close_requested(GtkWindow *window, gpointer data)
{
    App *app = data;
    if (app->closing || g_object_get_data(G_OBJECT(window), "quit-confirm-pending")) return TRUE;
    for (guint i = 0; i < app->tabs->len; i++) if (((Tab *)g_ptr_array_index(app->tabs, i))->serial) {
        g_object_set_data(G_OBJECT(window), "quit-confirm-pending", GINT_TO_POINTER(1));
        GtkAlertDialog *dialog = gtk_alert_dialog_new(_("Disconnect all serial sessions and quit?"));
        const char *buttons[] = {_("Cancel"), _("Disconnect and quit"), NULL}; gtk_alert_dialog_set_buttons(dialog, buttons); gtk_alert_dialog_set_cancel_button(dialog, 0);
        gtk_alert_dialog_choose(dialog, app->window, NULL, quit_done, g_object_ref(window)); g_object_unref(dialog); return TRUE;
    }
    quit(app); return TRUE;
}
static void header_search(GtkButton *button, gpointer data)
{
    (void)button; App *app = data;
    int index = gtk_notebook_get_current_page(app->notebook);
    GtkWidget *page = gtk_notebook_get_nth_page(app->notebook, index);
    Tab *tab = page ? g_object_get_data(G_OBJECT(page), "tab") : NULL;
    if (!tab || tab->closing) return;
    gtk_search_bar_set_search_mode(tab->search_bar, TRUE);
    gtk_widget_grab_focus(GTK_WIDGET(tab->search));
}
static void activate(GtkApplication *application, gpointer data)
{
    App *app = data; if (app->window) { gtk_window_present(app->window); return; }
    app->window = GTK_WINDOW(gtk_application_window_new(application));
    g_object_set_data(G_OBJECT(app->window), "tio-gui", app);
    gtk_window_set_title(app->window, "tio-gui " TIO_GUI_VERSION " — Serial"); gtk_window_set_default_size(app->window, 1000, 720);
    g_signal_connect(app->window, "close-request", G_CALLBACK(close_requested), app);
#ifdef G_OS_WIN32
    if (windows_console_native_font_path) {
        PangoFontMap *map = pango_context_get_font_map(gtk_widget_get_pango_context(GTK_WIDGET(app->window)));
        g_autoptr(GError) error = NULL;
        if (!pango_font_map_add_font_file(map, windows_console_native_font_path, &error)) {
            g_warning("Could not load bundled font: %s", error->message);
        } else {
            /* Preserve the system face/size; explicitly append the private
             * family because DirectWrite's system fallback omits private fonts. */
            g_autofree gchar *name = NULL;
            g_object_get(gtk_settings_get_default(), "gtk-font-name", &name, NULL);
            PangoFontDescription *description = pango_font_description_from_string(name ? name : "Segoe UI 10");
            g_autofree gchar *families = g_strdup_printf("%s,Noto Sans SC", pango_font_description_get_family(description));
            pango_font_description_set_family(description, families);
            g_autofree gchar *fallback = pango_font_description_to_string(description);
            g_object_set(gtk_settings_get_default(), "gtk-font-name", fallback, NULL);
            pango_font_description_free(description);
        }
    }
#endif
    windows_console_native_language(app->settings.language);
    windows_console_native_theme(app);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0); gtk_window_set_child(app->window, root);
    app->notebook = GTK_NOTEBOOK(gtk_notebook_new()); gtk_notebook_set_scrollable(app->notebook, TRUE);
    gtk_notebook_set_show_border(app->notebook, FALSE); gtk_widget_set_vexpand(GTK_WIDGET(app->notebook), TRUE);
    GtkWidget *chrome = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *actions = tio_adaptive_bar_new(2);
    gtk_widget_add_css_class(actions, "tio-header-actions");
    tio_release_ui_attach(app->window, GTK_WIDGET(app->notebook), actions,
                          app->settings.language, native_translate);
    gtk_box_append(GTK_BOX(chrome), actions);
    tio_ui_attach_unified_chrome(app->window, root, GTK_WIDGET(app->notebook), chrome);
    GtkWidget *settings = gtk_menu_button_new(); gtk_menu_button_set_label(GTK_MENU_BUTTON(settings), _("Tools"));
    tio_ui_message(settings, "i18n-label", "Tools");
    gtk_widget_set_tooltip_text(settings, _("Application settings"));
    tio_ui_message(settings, "i18n-tooltip", "Application settings");
    GtkWidget *popover = gtk_popover_new(); gtk_widget_set_halign(popover, GTK_ALIGN_START); gtk_popover_set_offset(GTK_POPOVER(popover), 12, 0); gtk_popover_set_child(GTK_POPOVER(popover), windows_console_preferences(app));
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(settings), popover); tio_adaptive_bar_append(actions, settings, 60);
    GtkWidget *search = gtk_button_new_from_icon_name("edit-find-symbolic");
    gtk_widget_set_tooltip_text(search, _("Search terminal…"));
    tio_ui_message(search, "i18n-tooltip", "Search terminal…");
    g_signal_connect(search, "clicked", G_CALLBACK(header_search), app);
    tio_adaptive_bar_append(actions, search, 80);
    GtkWidget *add = gtk_button_new_from_icon_name("list-add-symbolic"); gtk_button_set_has_frame(GTK_BUTTON(add), FALSE);
    gtk_widget_set_tooltip_text(add, _("New session")); tio_ui_message(add, "i18n-tooltip", "New session"); tio_adaptive_bar_append(actions, add, 90); g_signal_connect(add, "clicked", G_CALLBACK(add_clicked), app);
    gtk_notebook_set_action_widget(app->notebook, chrome, GTK_PACK_START);
    windows_console_install_css();
    windows_console_native_theme(app);
    for (guint i = 0; i < app->settings.tab_configs->len; i++) windows_console_new_tab(app, g_ptr_array_index(app->settings.tab_configs, i));
    if (!app->tabs->len) windows_console_new_tab(app, &app->settings.defaults);
#ifdef G_OS_WIN32
    app->system_theme_timer = g_timeout_add_seconds(1, windows_console_poll_system_theme, app);
#endif
    gtk_window_present(app->window);
}
int main(int argc, char **argv)
{
    if (argc == 2 && g_str_equal(argv[1], "--version")) { g_print("tio-gui %s (native serial)\n", TIO_GUI_VERSION); return 0; }
    windows_console_bundled_runtime();
    App app = {0}; app.tabs = g_ptr_array_new(); tio_settings_init(&app.settings);
    replace(&app.settings.language, "zh_CN");
    app.settings_path = g_build_filename(g_get_user_config_dir(), "tio-gui", "serial.ini", NULL);
    {
        g_autoptr(GError) error = NULL;
        if (!tio_settings_load_from_store(&app.settings, app.settings_path, &error)
            && !g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
            g_printerr("Settings: %s\n", error->message);
    }
    /* Earlier native builds saved an unused system language preference. */
    replace(&app.settings.language, native_language_normalize(app.settings.language));
    windows_console_native_language(app.settings.language);
    app.application = gtk_application_new("io.github.keithxc.tio_gui.serial", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app.application, "activate", G_CALLBACK(activate), &app);
    int result = g_application_run(G_APPLICATION(app.application), argc, argv);
    g_object_unref(app.application); tio_settings_clear(&app.settings); g_ptr_array_unref(app.tabs); g_free(app.settings_path); g_free(windows_console_native_font_path); return result;
}
