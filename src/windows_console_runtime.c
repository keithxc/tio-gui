/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_parity_ui.h"
#include "windows_console_private.h"
#include "windows_console_runtime.h"
#include "win_bench.h"
#include "ui_adaptive_metrics.h"
#ifdef __APPLE__
#include <mach-o/dyld.h>
#elif defined(G_OS_WIN32)
#include <windows.h>
#endif
#include "native_i18n.h"
#include "release_ui.h"
#include "win_wave.h"
#include "windows_workspace_ui.h"

gchar *windows_console_native_font_path;

const char *windows_console_native_translate(const char *id)
{
    return native_translate(id);
}
void windows_console_bundled_runtime(void)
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
    g_autofree gchar *share = g_build_filename(prefix, "share", NULL);
#ifdef G_OS_WIN32
    windows_console_native_font_path = g_build_filename(share, "fonts", "NotoSansSC-Regular.otf", NULL);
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
void windows_console_snapshot(Tab *tab)
{
    TioSessionConfig *c = &tab->config;
    replace(&c->device, entry(tab->device)); replace(&c->baud, entry(tab->baud));
    const char *bits[] = {"5", "6", "7", "8"}, *stops[] = {"1", "2"};
    const char *flow[] = {"none", "hard", "soft"};
    const char *endings[] = {"none", "lf", "cr", "crlf"};
    replace(&c->data_bits, bits[MIN(choice(tab->bits), 3)]);
    replace(&c->stop_bits, stops[MIN(choice(tab->stops), 1)]);
    replace(&c->parity, tio_serial_parity_value(choice(tab->parity)));
    replace(&c->flow, flow[MIN(choice(tab->flow), 2)]);
    replace(&c->line_ending, endings[MIN(choice(tab->ending), 3)]);
    replace(&c->log_file, entry(tab->log_path));
    c->local_echo = checked(tab->echo); c->hex_output = tab->display_mode == 1;
    c->dtr_default = choice(tab->dtr_default); c->rts_default = choice(tab->rts_default);
    c->reconnect = checked(tab->reconnect); c->logging = checked(tab->logging);
    /* Shared rotation controls write directly into config; keep their policy. */
}
gboolean windows_console_save(App *app, GError **error)
{
    tio_settings_clear_tabs(&app->settings);
    for (guint i = 0; i < app->tabs->len; i++) {
        Tab *tab = g_ptr_array_index(app->tabs, i); windows_console_snapshot(tab);
        tio_settings_add_tab(&app->settings, &tab->config);
    }
    g_autofree gchar *directory = g_path_get_dirname(app->settings_path);
    if (g_mkdir_with_parents(directory, 0700) < 0) {
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno)); return FALSE;
    }
    gboolean saved = tio_settings_save_to_store(&app->settings, app->settings_path, error);
    if (saved) windows_workspace_refresh(app);
    return saved;
}
void windows_console_native_language(const char *language)
{
    native_set_language(native_language_normalize(language));
    tio_ui_adaptive_metrics_refresh(gdk_display_get_default());
}
void windows_console_native_theme(App *app)
{
    GtkSettings *settings = gtk_settings_get_default();
    if (!g_strcmp0(app->settings.theme, "system")) {
#ifdef G_OS_WIN32
        DWORD light = 1, size = sizeof light;
        if (RegGetValueW(HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &size) == ERROR_SUCCESS) {
            tio_retro_sync_native_palette(light == 0);
            gboolean current = FALSE;
            g_object_get(settings, "gtk-application-prefer-dark-theme", &current, NULL);
            if (current != (light == 0)) g_object_set(settings, "gtk-application-prefer-dark-theme", light == 0, NULL);
            tio_retro_apply_palette(light == 0); return;
        }
#endif
        tio_retro_sync_palette("system");
        gtk_settings_reset_property(settings, "gtk-application-prefer-dark-theme"); tio_retro_sync_palette("system");
    } else {
        gboolean dark = !g_strcmp0(app->settings.theme, "dark");
        tio_retro_sync_palette(app->settings.theme);
        g_object_set(settings, "gtk-application-prefer-dark-theme", dark, NULL); tio_retro_apply_palette(dark);
    }
}
#ifdef G_OS_WIN32
gboolean windows_console_poll_system_theme(gpointer data)
{
    App *app = data;
    if (!g_strcmp0(app->settings.theme, "system")) windows_console_native_theme(app);
    return G_SOURCE_CONTINUE;
}
#endif
#include "native_widget_i18n.h"

static void preferences_changed(GtkDropDown *dropdown, GParamSpec *pspec, gpointer data)
{
    (void)pspec; App *app = data;
    if (app->translating) return;
    const char *themes[] = {"system", "light", "dark"};
    guint selected = choice(dropdown);
    if (dropdown == app->theme && selected < G_N_ELEMENTS(themes)) {
        replace(&app->settings.theme, themes[selected]); windows_console_native_theme(app);
    } else if (dropdown == app->language && native_language_id(selected) != NULL) {
        if (!g_strcmp0(app->settings.language, native_language_id(selected))) return;
        replace(&app->settings.language, native_language_id(selected)); windows_console_native_language(app->settings.language);
        app->translating = TRUE;
        native_translate_widgets(GTK_WIDGET(app->window));
        GListModel *windows = gtk_window_get_toplevels();
        for (guint i = 0; i < g_list_model_get_n_items(windows); i++) {
            g_autoptr(GtkWindow) window = g_list_model_get_item(windows, i);
            if (gtk_window_get_transient_for(window) == app->window) {
                native_translate_widgets(GTK_WIDGET(window));
                gtk_window_set_title(window, translated_label(GTK_WIDGET(window), "i18n-title", gtk_window_get_title(window)));
            }
        }
        tio_release_ui_set_language(app->window, app->settings.language);
        app->translating = FALSE;
    }
    g_autoptr(GError) error = NULL;
    if (!windows_console_save(app, &error)) {
        GtkAlertDialog *dialog = gtk_alert_dialog_new("%s", error->message);
        gtk_alert_dialog_show(dialog, app->window); g_object_unref(dialog);
    }
}
GtkWidget *windows_console_preferences(App *app)
{
    TioAppearanceUi ui = tio_appearance_ui_new(native_language_names(), native_language_index(app->settings.language),
        !g_strcmp0(app->settings.theme, "dark") ? 2 : !g_strcmp0(app->settings.theme, "light") ? 1 : 0);
    append(ui.root, win_wave_mouse_preference(app));
    windows_workspace_preferences(app, ui.root);
    append(ui.root, tio_release_ui_menu_button(app->window));
    win_bench_menu(ui.root, app);
    app->theme = ui.theme; app->language = ui.language;
    tio_adaptive_dropdown_configure(app->theme, FALSE);
    tio_adaptive_dropdown_configure(app->language, FALSE);
    g_object_set_data(G_OBJECT(app->language), "user-content", GINT_TO_POINTER(1));
    g_signal_connect(app->theme, "notify::selected", G_CALLBACK(preferences_changed), app);
    g_signal_connect(app->language, "notify::selected", G_CALLBACK(preferences_changed), app);
    return ui.root;
}

/* Keep retro_theme.h palette state and its settings callback in this module. */
void windows_console_install_css(void)
{
    tio_workspace_install_css();
}
