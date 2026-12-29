/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_console_private.h"
#include "log_io_ui.h"
#include "serial_tools.h"
#include "native_i18n.h"
#include "ui_adaptive_metrics.h"
#include "release_ui.h"
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <CoreFoundation/CoreFoundation.h>
#elif defined(G_OS_WIN32)
#include <windows.h>
#endif
static GtkWidget *preferences(App *app);

static gchar *native_font_path;
static void bundled_runtime(void)
{
    g_autofree gchar *prefix = NULL;
#ifdef __APPLE__
    uint32_t size = 0; _NSGetExecutablePath(NULL, &size);
    g_autofree gchar *path = g_malloc(size);
    if (_NSGetExecutablePath(path, &size)) return;
    g_autofree gchar *directory = g_path_get_dirname(path);
    prefix = g_canonicalize_filename("../Resources", directory);
#elif defined(G_OS_WIN32)
    wchar_t path[32768]; DWORD length = GetModuleFileNameW(NULL, path, G_N_ELEMENTS(path));
    if (!length || length >= G_N_ELEMENTS(path)) return;
    g_autofree gchar *utf8 = g_utf16_to_utf8((gunichar2 *)path, length, NULL, NULL, NULL);
    g_autofree gchar *directory = g_path_get_dirname(utf8);
    prefix = g_canonicalize_filename("..", directory);
#else
    return;
#endif
#ifdef __APPLE__
    g_autofree gchar *executables = g_canonicalize_filename("../MacOS", prefix);
    g_autofree gchar *runtime_path = g_strdup_printf("%s:/usr/bin:/bin:/usr/sbin:/sbin", executables);
    g_autofree gchar *transfer_helper = g_build_filename(executables, "sz", NULL);
    if (g_file_test(transfer_helper, G_FILE_TEST_IS_EXECUTABLE)) g_setenv("PATH", runtime_path, TRUE);
#endif
    g_autofree gchar *share = g_build_filename(prefix, "share", NULL);
#ifdef G_OS_WIN32
    native_font_path = g_build_filename(share, "fonts", "NotoSansSC-Regular.otf", NULL);
#endif
    g_autofree gchar *schemas = g_build_filename(share, "glib-2.0", "schemas", NULL);
    if (!g_file_test(schemas, G_FILE_TEST_IS_DIR)) return;
    g_setenv("XDG_DATA_DIRS", share, TRUE); g_setenv("GSETTINGS_SCHEMA_DIR", schemas, TRUE);
    g_setenv("GSETTINGS_BACKEND", "memory", TRUE);
    g_autofree gchar *template_path = g_build_filename(prefix, "loaders.cache.in", NULL);
    g_autofree gchar *template = NULL;
    g_file_get_contents(template_path, &template, NULL, NULL);
#ifdef G_OS_WIN32
    if (!template) {
        g_autofree gchar *helper = g_build_filename(prefix, "bin", "gdk-pixbuf-query-loaders.exe", NULL);
        g_autofree gchar *modules = g_build_filename(prefix, "lib", "gdk-pixbuf-2.0", "2.10.0", "loaders", NULL);
        g_setenv("GDK_PIXBUF_MODULEDIR", modules, TRUE);
        g_autoptr(GSubprocess) query = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, helper, NULL);
        if (query) g_subprocess_communicate_utf8(query, NULL, NULL, &template, NULL, NULL);
    }
#endif
    if (template) {
        g_auto(GStrv) pieces = g_strsplit(template, "@BUNDLE_RESOURCES@", -1);
        g_autofree gchar *cache = g_strjoinv(prefix, pieces);
        g_autofree gchar *directory = g_build_filename(g_get_user_cache_dir(), "tio-gui", NULL);
        g_mkdir_with_parents(directory, 0700);
        g_autofree gchar *digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, prefix, -1);
        g_autofree gchar *path = g_build_filename(directory, digest, NULL);
        if (g_file_set_contents(path, cache, -1, NULL)) g_setenv("GDK_PIXBUF_MODULE_FILE", path, TRUE);
    }
}

void tio_native_console_native_language(const char *language)
{
    native_set_language(native_language_normalize(language));
    tio_ui_adaptive_metrics_refresh(gdk_display_get_default());
}
#ifdef __APPLE__
gboolean tio_native_console_macos_system_dark(void)
{
    /* Read the global preference, not GTK/NSApp's possibly forced appearance.
     * Synchronize the read cache so an OS appearance change is visible while
     * the application remains open. No preferences are written here. */
    CFPreferencesSynchronize(kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
    CFPropertyListRef value = CFPreferencesCopyValue(CFSTR("AppleInterfaceStyle"),
        kCFPreferencesAnyApplication, kCFPreferencesCurrentUser, kCFPreferencesAnyHost);
    gboolean dark = value && CFGetTypeID(value) == CFStringGetTypeID() && CFEqual(value, CFSTR("Dark"));
    if (value) CFRelease(value);
    return dark;
}
#endif
void tio_native_console_native_theme(App *app)
{
    GtkSettings *settings = gtk_settings_get_default();
    if (!g_strcmp0(app->settings.theme, "system")) {
#ifdef __APPLE__
        gboolean dark = tio_native_console_macos_system_dark(), current = FALSE;
        tio_retro_sync_native_palette(dark);
        g_object_get(settings, "gtk-application-prefer-dark-theme", &current, NULL);
        if (current != dark) g_object_set(settings, "gtk-application-prefer-dark-theme", dark, NULL);
        tio_retro_apply_palette(dark);
        return;
#endif
#ifdef G_OS_WIN32
        DWORD light = 1, size = sizeof light;
        if (RegGetValueW(HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &size) == ERROR_SUCCESS) {
            tio_retro_sync_native_palette(light == 0);
            gboolean current = FALSE;
            g_object_get(settings, "gtk-application-prefer-dark-theme", &current, NULL);
            if (current != (light == 0))
                g_object_set(settings, "gtk-application-prefer-dark-theme", light == 0, NULL);
            tio_retro_apply_palette(light == 0);
            return;
        }
#endif
        tio_retro_sync_palette("system");
        gtk_settings_reset_property(settings, "gtk-application-prefer-dark-theme");
        tio_retro_sync_palette("system");
    } else {
        gboolean dark = !g_strcmp0(app->settings.theme, "dark");
        tio_retro_sync_palette(app->settings.theme);
        g_object_set(settings, "gtk-application-prefer-dark-theme", dark, NULL);
        tio_retro_apply_palette(dark);
    }
}
#if defined(G_OS_WIN32) || defined(__APPLE__)
gboolean tio_native_console_poll_system_theme(gpointer data)
{
    App *app = data;
    if (!g_strcmp0(app->settings.theme, "system")) tio_native_console_native_theme(app);
    return G_SOURCE_CONTINUE;
}
#endif
#include "native_widget_i18n.h"

void tio_native_console_translate_widgets(GtkWidget *widget)
{
    native_translate_widgets(widget);
}
static void preferences_changed(GtkDropDown *dropdown, GParamSpec *pspec, gpointer data)
{
    (void)pspec; App *app = data;
    if (app->translating) return;
    const char *themes[] = {"system", "light", "dark"};
    guint selected = tio_native_console_choice(dropdown);
    if (dropdown == app->theme && selected < G_N_ELEMENTS(themes)) {
        tio_native_console_replace(&app->settings.theme, themes[selected]); tio_native_console_native_theme(app);
    } else if (dropdown == app->language && native_language_id(selected) != NULL) {
        if (!g_strcmp0(app->settings.language, native_language_id(selected))) return;
        tio_native_console_replace(&app->settings.language, native_language_id(selected)); tio_native_console_native_language(app->settings.language);
        app->translating = TRUE;
        tio_native_console_translate_widgets(GTK_WIDGET(app->window));
        for (guint i = 0; i < app->tabs->len; i++) {
            Tab *tab = g_ptr_array_index(app->tabs, i);
            tio_native_console_translate_widgets(GTK_WIDGET(tab->quick_window));
            gtk_window_set_title(tab->quick_window, _("Customize quick buttons"));
        }
        GListModel *windows = gtk_window_get_toplevels();
        for (guint i = 0; i < g_list_model_get_n_items(windows); i++) {
            g_autoptr(GtkWindow) window = g_list_model_get_item(windows, i);
            if (gtk_window_get_transient_for(window) == app->window) {
                tio_native_console_translate_widgets(GTK_WIDGET(window)); gtk_window_set_title(window, translated_label(GTK_WIDGET(window), "i18n-title", gtk_window_get_title(window)));
            }
        }
        tio_release_ui_set_language(app->window, app->settings.language);
        app->translating = FALSE;
    }
    g_autoptr(GError) error = NULL;
    if (!tio_native_console_save(app, &error)) {
        GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", error->message);
        gtk_alert_dialog_show(dialog, app->window); g_object_unref(dialog);
    }
}
static GtkWidget *preferences(App *app)
{
    TioAppearanceUi ui = tio_appearance_ui_new(native_language_names(), native_language_index(app->settings.language),
        !g_strcmp0(app->settings.theme, "dark") ? 2 : !g_strcmp0(app->settings.theme, "light") ? 1 : 0);
    app->theme = ui.theme; app->language = ui.language;
    gtk_widget_set_size_request(ui.root, -1, -1);
    tio_adaptive_dropdown_configure(app->theme, FALSE);
    tio_adaptive_dropdown_configure(app->language, FALSE);
    g_object_set_data(G_OBJECT(app->language), "user-content", GINT_TO_POINTER(1));
    g_signal_connect(app->theme, "notify::selected", G_CALLBACK(preferences_changed), app);
    g_signal_connect(app->language, "notify::selected", G_CALLBACK(preferences_changed), app);
    tio_native_console_tools_preferences(ui.root, app);
    return ui.root;
}
static void add_clicked(GtkButton *b, gpointer data) { (void)b; App *app = data; tio_native_console_new_tab(app, &app->settings.defaults); }
static void header_search(GtkButton *button, gpointer data)
{
    (void)button; App *app = data;
    GtkWidget *page = gtk_notebook_get_nth_page(app->notebook, gtk_notebook_get_current_page(app->notebook));
    Tab *tab = page ? g_object_get_data(G_OBJECT(page), "tab") : NULL;
    if (tab && !tab->closing) tio_native_console_show_search(NULL, tab);
}
static void show_preferences(GtkButton *button, gpointer data)
{
    (void)button; GtkWindow *window = data;
    if (!gtk_widget_get_realized(GTK_WIDGET(window))) tio_adaptive_window_clamp_min(window);
    gtk_window_present(window);
}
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
        if (tab->log_closing || (tab->capture && !tio_capture_finished(tab->capture)) ||
            g_object_get_data(G_OBJECT(tab->page), "close-log-error-pending")) return G_SOURCE_CONTINUE;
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
    app->quit_timer = 0;
    for (guint i = 0; i < app->tabs->len; i++) tio_native_console_tab_free(g_ptr_array_index(app->tabs, i));
    g_ptr_array_set_size(app->tabs, 0);
    g_object_set_data(G_OBJECT(app->window), "tio-gui", NULL); gtk_window_destroy(app->window);
    return G_SOURCE_REMOVE;
}
void tio_native_console_quit(App *app)
{
    if (app->closing) return;
    g_autoptr(GError) error = NULL;
    if (!tio_native_console_save(app, &error)) {
        GtkAlertDialog *dialog = gtk_alert_dialog_new(_("Could not save settings: %s"), error->message); gtk_alert_dialog_show(dialog, app->window); g_object_unref(dialog); return;
    }
    app->closing = TRUE; gtk_widget_set_sensitive(GTK_WIDGET(app->notebook), FALSE);
    g_clear_handle_id(&app->system_theme_timer, g_source_remove);
    for (guint i = 0; i < app->tabs->len; i++) {
        Tab *tab = g_ptr_array_index(app->tabs, i);
        tab->closing = TRUE; tio_native_console_stop_tab(tab);
    }
    if (finish_quit(app) == G_SOURCE_CONTINUE) app->quit_timer = g_timeout_add(30, finish_quit, app);
}
static void quit_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWindow) window = data; App *app = g_object_get_data(G_OBJECT(window), "tio-gui");
    g_object_set_data(G_OBJECT(window), "quit-confirm-pending", NULL);
    if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, NULL) == 1 && app && !app->closing) tio_native_console_quit(app);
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
    tio_native_console_quit(app); return TRUE;
}
void tio_native_console_activate(GtkApplication *application, gpointer data)
{
    App *app = data; if (app->window) { gtk_window_present(app->window); return; }
    app->window = GTK_WINDOW(gtk_application_window_new(application));
    g_object_set_data(G_OBJECT(app->window), "tio-gui", app);
    gtk_window_set_title(app->window, "tio-gui " TIO_GUI_VERSION " — Serial");
    g_signal_connect(app->window, "close-request", G_CALLBACK(close_requested), app);
#ifdef G_OS_WIN32
    if (native_font_path) {
        PangoFontMap *map = pango_context_get_font_map(gtk_widget_get_pango_context(GTK_WIDGET(app->window)));
        g_autoptr(GError) error = NULL;
        if (!pango_font_map_add_font_file(map, native_font_path, &error)) {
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
    tio_native_console_native_language(app->settings.language);
    tio_native_console_native_theme(app);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0); gtk_window_set_child(app->window, root);
    app->notebook = GTK_NOTEBOOK(gtk_notebook_new()); gtk_notebook_set_scrollable(app->notebook, TRUE);
    g_signal_connect(app->notebook, "page-reordered", G_CALLBACK(tio_native_console_tabs_reordered), app);
    gtk_notebook_set_show_border(app->notebook, FALSE); gtk_widget_set_vexpand(GTK_WIDGET(app->notebook), TRUE);
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    tio_ui_attach_unified_chrome(app->window, root, GTK_WIDGET(app->notebook), actions);
    GtkWidget *header_actions = tio_adaptive_bar_new(4);
    gtk_widget_add_css_class(header_actions, "tio-header-actions");
    tio_release_ui_attach(app->window, GTK_WIDGET(app->notebook), header_actions,
                          app->settings.language, native_translate);
    gtk_box_append(GTK_BOX(actions), header_actions);
    GtkWidget *tools = gtk_menu_button_new(); gtk_menu_button_set_label(GTK_MENU_BUTTON(tools), _("Tools"));
    tio_ui_message(tools, "i18n-label", "Tools");
    gtk_widget_set_tooltip_text(tools, _("Tools")); tio_ui_message(tools, "i18n-tooltip", "Tools");
    GtkWidget *tools_popover = gtk_popover_new(); gtk_popover_set_has_arrow(GTK_POPOVER(tools_popover), FALSE);
    gtk_widget_set_halign(tools_popover, GTK_ALIGN_START); gtk_popover_set_child(GTK_POPOVER(tools_popover), tio_native_console_tools_menu(app));
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(tools), tools_popover); tio_adaptive_bar_append(header_actions, tools, 60);
    GtkWidget *settings = gtk_button_new_from_icon_name("emblem-system-symbolic");
    gtk_widget_set_tooltip_text(settings, _("Application settings"));
    tio_ui_message(settings, "i18n-tooltip", "Application settings");
    GtkWindow *preferences_window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(preferences_window, _("Settings"));
    tio_ui_message(GTK_WIDGET(preferences_window), "i18n-title", "Settings");
    gtk_window_set_transient_for(preferences_window, app->window);
    gtk_window_set_destroy_with_parent(preferences_window, TRUE);
    gtk_window_set_hide_on_close(preferences_window, TRUE);
    gtk_window_set_default_size(preferences_window, 520, 620);
    GtkWidget *preferences_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(preferences_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(preferences_scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(preferences_scroll), 620);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(preferences_scroll), preferences(app));
    gtk_window_set_child(preferences_window, preferences_scroll);
    g_signal_connect(settings, "clicked", G_CALLBACK(show_preferences), preferences_window);
    tio_adaptive_bar_append(header_actions, settings, 30);
    GtkWidget *search = gtk_button_new_from_icon_name("edit-find-symbolic");
    gtk_widget_set_tooltip_text(search, _("Search terminal…"));
    tio_ui_message(search, "i18n-tooltip", "Search terminal…");
    g_signal_connect(search, "clicked", G_CALLBACK(header_search), app);
    tio_adaptive_bar_append(header_actions, search, 80);
    GtkWidget *add = gtk_button_new_from_icon_name("list-add-symbolic"); gtk_button_set_has_frame(GTK_BUTTON(add), FALSE);
    gtk_widget_set_tooltip_text(add, _("New session")); tio_adaptive_bar_append(header_actions, add, 90); g_signal_connect(add, "clicked", G_CALLBACK(add_clicked), app);
    gtk_notebook_set_action_widget(app->notebook, actions, GTK_PACK_START);
    tio_workspace_install_css();
    tio_native_console_native_theme(app);
    if (app->settings.restore_tabs) for (guint i = 0; i < app->settings.tab_configs->len; i++) tio_native_console_new_tab(app, g_ptr_array_index(app->settings.tab_configs, i));
    if (!app->tabs->len) tio_native_console_new_tab(app, &app->settings.defaults);
#if defined(G_OS_WIN32) || defined(__APPLE__)
    app->system_theme_timer = g_timeout_add_seconds(1, tio_native_console_poll_system_theme, app);
#endif
    gtk_window_set_default_size(app->window, 1000, 720);
    gtk_window_present(app->window);
}

int tio_native_console_run(int argc, char **argv)
{
    if (argc == 2 && g_str_equal(argv[1], "--version")) { g_print("tio-gui %s (native serial)\n", TIO_GUI_VERSION); return 0; }
    bundled_runtime();
    App app = {0}; app.tabs = g_ptr_array_new(); tio_settings_init(&app.settings);
    tio_native_console_replace(&app.settings.language, "zh_CN");
    app.settings_path = g_build_filename(g_get_user_config_dir(), "tio-gui", "serial.ini", NULL);
    {
        g_autoptr(GError) error = NULL;
        if (!tio_settings_load_from_store(&app.settings, app.settings_path, &error)
            && !g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
            g_printerr("Settings: %s\n", error->message);
    }
    /* Before 0.4.0 these saved options were unused: native logs always appended raw bytes. */
    if (!app.settings.native_tools_version) {
        app.settings.restore_tabs = TRUE;
        app.settings.defaults.log_append = TRUE; app.settings.defaults.log_strip = FALSE;
        for (guint i = 0; i < app.settings.tab_configs->len; i++) {
            TioSessionConfig *config = g_ptr_array_index(app.settings.tab_configs, i); config->log_append = TRUE; config->log_strip = FALSE;
        }
        for (guint i = 0; i < app.settings.profiles->len; i++) {
            TioProfile *profile = g_ptr_array_index(app.settings.profiles, i); profile->session.log_append = TRUE; profile->session.log_strip = FALSE;
        }
        app.settings.native_tools_version = 1;
    }
    /* Earlier native builds saved an unused system language preference. */
    tio_native_console_replace(&app.settings.language, native_language_normalize(app.settings.language));
    tio_native_console_native_language(app.settings.language);
    app.application = gtk_application_new("io.github.keithxc.tio_gui.serial", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app.application, "activate", G_CALLBACK(tio_native_console_activate), &app);
    int result = g_application_run(G_APPLICATION(app.application), argc, argv);
    g_object_unref(app.application); tio_settings_clear(&app.settings); g_ptr_array_unref(app.tabs); g_free(app.settings_path); g_free(native_font_path); return result;
}
