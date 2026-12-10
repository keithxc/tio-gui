/* SPDX-License-Identifier: GPL-3.0-only */
#include "windows_console_private.h"
#include "windows_console_runtime.h"
#ifdef __APPLE__
#include <mach-o/dyld.h>
#elif defined(G_OS_WIN32)
#include <windows.h>
#endif
#include "native_catalog.h"

static gboolean native_chinese = TRUE;
gchar *windows_console_native_font_path;

const char *windows_console_native_translate(const char *id)
{
    if (!native_chinese) return id;
    gsize low = 0, high = G_N_ELEMENTS(native_catalog);
    while (low < high) {
        gsize mid = low + (high - low) / 2;
        int order = strcmp(id, native_catalog[mid].id);
        if (!order) return native_catalog[mid].value;
        if (order < 0) high = mid; else low = mid + 1;
    }
    return id;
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
    const char *parity[] = {"none", "odd", "even"}, *flow[] = {"none", "hard", "soft"};
    const char *endings[] = {"none", "lf", "cr", "crlf"};
    replace(&c->data_bits, bits[MIN(choice(tab->bits), 3)]);
    replace(&c->stop_bits, stops[MIN(choice(tab->stops), 1)]);
    replace(&c->parity, parity[MIN(choice(tab->parity), 2)]);
    replace(&c->flow, flow[MIN(choice(tab->flow), 2)]);
    replace(&c->line_ending, endings[MIN(choice(tab->ending), 3)]);
    replace(&c->log_file, entry(tab->log_path));
    c->local_echo = checked(tab->echo); c->hex_output = gtk_toggle_button_get_active(tab->hex_rx);
    c->reconnect = checked(tab->reconnect); c->logging = checked(tab->logging);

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
    return tio_settings_save_to_store(&app->settings, app->settings_path, error);
}
void windows_console_native_language(const char *language)
{
    native_chinese = g_strcmp0(language, "en") != 0;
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
            gboolean current = FALSE;
            g_object_get(settings, "gtk-application-prefer-dark-theme", &current, NULL);
            if (current != (light == 0)) g_object_set(settings, "gtk-application-prefer-dark-theme", light == 0, NULL);
            tio_retro_apply_palette(light == 0); return;
        }
#endif
        gtk_settings_reset_property(settings, "gtk-application-prefer-dark-theme"); tio_retro_sync_palette("system");
    } else {
        gboolean dark = !g_strcmp0(app->settings.theme, "dark");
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
static const char *translated_label(const char *value)
{
    if (!value) return NULL;
    for (guint i = 0; i < G_N_ELEMENTS(native_catalog); i++)
        if (!g_strcmp0(value, native_catalog[i].id) || !g_strcmp0(value, native_catalog[i].value))
            return windows_console_native_translate(native_catalog[i].id);
    return value;
}
static void translate_widgets(GtkWidget *widget)
{
    if (g_object_get_data(G_OBJECT(widget), "user-content")) return;
    const char *tooltip = gtk_widget_get_tooltip_text(widget);
    if (tooltip) { g_autofree gchar *copy = g_strdup(translated_label(tooltip)); gtk_widget_set_tooltip_text(widget, copy); }
    if (GTK_IS_DROP_DOWN(widget)) {
        GListModel *model = gtk_drop_down_get_model(GTK_DROP_DOWN(widget));
        if (GTK_IS_STRING_LIST(model)) {
            guint selected = choice(GTK_DROP_DOWN(widget));
            guint count = g_list_model_get_n_items(model); gchar **items = g_new0(gchar *, count + 1);
            for (guint i = 0; i < count; i++) items[i] = g_strdup(translated_label(gtk_string_list_get_string(GTK_STRING_LIST(model), i)));
            GtkStringList *replacement = gtk_string_list_new((const char *const *)items);
            gtk_drop_down_set_model(GTK_DROP_DOWN(widget), G_LIST_MODEL(replacement));
            gtk_drop_down_set_selected(GTK_DROP_DOWN(widget), selected); g_object_unref(replacement); g_strfreev(items);
        }
        return;
    }
    if (GTK_IS_ENTRY(widget)) {
        const char *placeholder = gtk_entry_get_placeholder_text(GTK_ENTRY(widget));
        if (placeholder) { g_autofree gchar *copy = g_strdup(translated_label(placeholder)); gtk_entry_set_placeholder_text(GTK_ENTRY(widget), copy); }
        return;
    }
    if (GTK_IS_SEARCH_ENTRY(widget)) {
        gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(widget), _("Search terminal…")); return;
    }
    if (GTK_IS_LABEL(widget)) {
        g_autofree gchar *copy = g_strdup(translated_label(gtk_label_get_text(GTK_LABEL(widget))));
        gtk_label_set_text(GTK_LABEL(widget), copy); return;
    }
    if (GTK_IS_BUTTON(widget) && gtk_button_get_label(GTK_BUTTON(widget))) {
        g_autofree gchar *copy = g_strdup(translated_label(gtk_button_get_label(GTK_BUTTON(widget))));
        gtk_button_set_label(GTK_BUTTON(widget), copy); return;
    }
    if (GTK_IS_CHECK_BUTTON(widget)) {
        g_autofree gchar *copy = g_strdup(translated_label(gtk_check_button_get_label(GTK_CHECK_BUTTON(widget))));
        gtk_check_button_set_label(GTK_CHECK_BUTTON(widget), copy); return;
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) translate_widgets(child);
}
static void preferences_changed(GtkDropDown *dropdown, GParamSpec *pspec, gpointer data)
{
    (void)pspec; App *app = data;
    if (app->translating) return;
    const char *themes[] = {"system", "light", "dark"};
    const char *languages[] = {"zh_CN", "en"};
    guint selected = choice(dropdown);
    if (dropdown == app->theme && selected < G_N_ELEMENTS(themes)) {
        replace(&app->settings.theme, themes[selected]); windows_console_native_theme(app);
    } else if (dropdown == app->language && selected < G_N_ELEMENTS(languages)) {
        if (!g_strcmp0(app->settings.language, languages[selected])) return;
        replace(&app->settings.language, languages[selected]); windows_console_native_language(app->settings.language);
        app->translating = TRUE;
        translate_widgets(GTK_WIDGET(app->window));
        for (guint i = 0; i < app->tabs->len; i++) {
            Tab *tab = g_ptr_array_index(app->tabs, i);
            translate_widgets(GTK_WIDGET(tab->quick_window));
            gtk_window_set_title(tab->quick_window, _("Customize quick buttons"));
        }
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
    const char *languages[] = {"简体中文", "English", NULL};
    TioAppearanceUi ui = tio_appearance_ui_new(languages, !g_strcmp0(app->settings.language, "en"),
        !g_strcmp0(app->settings.theme, "dark") ? 2 : !g_strcmp0(app->settings.theme, "light") ? 1 : 0);
    app->theme = ui.theme; app->language = ui.language;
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
