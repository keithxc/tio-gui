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

#ifdef G_OS_WIN32
static gchar *win_run_hidden_stdout(const char *exe, const char *moduledir)
{
    g_autofree gunichar2 *w_exe = g_utf8_to_utf16(exe, -1, NULL, NULL, NULL);
    if (!w_exe) return NULL;
    g_autofree gchar *cmd = g_strdup_printf("\"%s\"", exe);
    g_autofree gunichar2 *w_cmd = g_utf8_to_utf16(cmd, -1, NULL, NULL, NULL);
    if (!w_cmd) return NULL;
    if (moduledir) g_setenv("GDK_PIXBUF_MODULEDIR", moduledir, TRUE);

    SECURITY_ATTRIBUTES sa = {sizeof(SECURITY_ATTRIBUTES), NULL, TRUE};
    HANDLE read_pipe = NULL, write_pipe = NULL;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 0)) return NULL;
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si = {0};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = write_pipe;
    si.hStdError = write_pipe;
    PROCESS_INFORMATION pi = {0};

    BOOL ok = CreateProcessW((LPCWSTR)w_exe, (LPWSTR)w_cmd, NULL, NULL, TRUE,
                             CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(write_pipe);
    if (!ok) {
        CloseHandle(read_pipe);
        return NULL;
    }

    GString *out = g_string_new(NULL);
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(read_pipe, buf, sizeof(buf), &got, NULL) && got > 0)
        g_string_append_len(out, buf, (gssize)got);
    CloseHandle(read_pipe);
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (code != 0 || out->len == 0) {
        g_string_free(out, TRUE);
        return NULL;
    }
    return g_string_free(out, FALSE);
}

static gboolean win_has_font_family(PangoFontMap *map, const char *target)
{
    PangoFontFamily **families = NULL;
    int n = 0;
    pango_font_map_list_families(map, &families, &n);
    gboolean found = FALSE;
    for (int i = 0; i < n; ++i) {
        if (!g_ascii_strcasecmp(pango_font_family_get_name(families[i]), target)) {
            found = TRUE;
            break;
        }
    }
    g_free(families);
    return found;
}

static gboolean win_ensure_bundled_font(PangoFontMap *map)
{
    static gboolean loaded = FALSE;
    static gboolean attempted = FALSE;
    if (attempted) return loaded;
    attempted = TRUE;
    if (!windows_console_native_font_path ||
        !g_file_test(windows_console_native_font_path, G_FILE_TEST_IS_REGULAR))
        return FALSE;
    g_autoptr(GError) error = NULL;
    if (!pango_font_map_add_font_file(map, windows_console_native_font_path, &error)) {
        g_warning("Could not load bundled font: %s", error->message);
        return FALSE;
    }
    loaded = TRUE;
    return TRUE;
}
#endif

void windows_console_apply_ui_font(App *app)
{
#ifdef G_OS_WIN32
    if (!app || !app->window) return;
    PangoFontMap *map = pango_context_get_font_map(gtk_widget_get_pango_context(GTK_WIDGET(app->window)));
    if (!map) return;

    static int base_size = 0;
    static gboolean base_abs = FALSE;
    GtkSettings *settings = gtk_settings_get_default();
    if (!base_size) {
        g_autofree gchar *current = NULL;
        g_object_get(settings, "gtk-font-name", &current, NULL);
        PangoFontDescription *desc = pango_font_description_from_string(current ? current : "Segoe UI 9");
        base_size = pango_font_description_get_size(desc);
        base_abs = pango_font_description_get_size_is_absolute(desc);
        if (base_size <= 0) { base_size = 9 * PANGO_SCALE; base_abs = FALSE; }
        pango_font_description_free(desc);
    }

    const char *lang = app->settings.language ? app->settings.language : "zh_CN";
    gboolean has_yahei = win_has_font_family(map, "Microsoft YaHei UI");
    gboolean has_jhenghei = win_has_font_family(map, "Microsoft JhengHei UI");
    gboolean has_yugothic = win_has_font_family(map, "Yu Gothic UI");
    gboolean has_malgun = win_has_font_family(map, "Malgun Gothic");

    const char *family_list = NULL;
    if (g_str_has_prefix(lang, "zh_TW")) {
        if (has_jhenghei) family_list = "Microsoft JhengHei UI,Segoe UI";
        else if (has_yahei) family_list = "Microsoft YaHei UI,Segoe UI";
        else {
            win_ensure_bundled_font(map);
            family_list = "Noto Sans SC,Segoe UI";
        }
    } else if (g_str_has_prefix(lang, "zh")) {
        if (has_yahei) family_list = "Microsoft YaHei UI,Segoe UI";
        else {
            win_ensure_bundled_font(map);
            family_list = "Noto Sans SC,Segoe UI";
        }
    } else if (g_str_has_prefix(lang, "ja")) {
        if (has_yugothic) family_list = "Yu Gothic UI,Segoe UI";
        else {
            win_ensure_bundled_font(map);
            family_list = "Noto Sans SC,Segoe UI";
        }
    } else if (g_str_has_prefix(lang, "ko")) {
        if (has_malgun) family_list = "Malgun Gothic,Segoe UI";
        else {
            win_ensure_bundled_font(map);
            family_list = "Noto Sans SC,Segoe UI";
        }
    } else {
        if (has_yahei) family_list = "Segoe UI,Microsoft YaHei UI";
        else {
            win_ensure_bundled_font(map);
            family_list = "Segoe UI,Noto Sans SC";
        }
    }

    PangoFontDescription *desc = pango_font_description_new();
    pango_font_description_set_family(desc, family_list);
    if (base_abs) pango_font_description_set_absolute_size(desc, base_size);
    else pango_font_description_set_size(desc, base_size);
    g_autofree gchar *font_str = pango_font_description_to_string(desc);
    pango_font_description_free(desc);

    g_autofree gchar *existing = NULL;
    g_object_get(settings, "gtk-font-name", &existing, NULL);
    if (g_strcmp0(existing, font_str) != 0)
        g_object_set(settings, "gtk-font-name", font_str, NULL);
#else
    (void)app;
#endif
}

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
#ifdef G_OS_WIN32
    g_setenv("GIO_USE_VFS", "local", FALSE);
    g_setenv("GTK_USE_PORTAL", "0", FALSE);
    g_setenv("DBUS_SESSION_BUS_ADDRESS", "", FALSE);
#endif

    g_autofree gchar *cache_dir = g_build_filename(g_get_user_cache_dir(), "tio-gui", NULL);
    g_mkdir_with_parents(cache_dir, 0700);
    g_autofree gchar *digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, prefix, -1);
    g_autofree gchar *cache_path = g_build_filename(cache_dir, digest, NULL);

    g_autofree gchar *template_path = g_build_filename(prefix, "loaders.cache.in", NULL);
    g_autofree gchar *template = NULL;
    g_file_get_contents(template_path, &template, NULL, NULL);
    if (template) {
        g_autofree gchar *posix_prefix = g_strdup(prefix);
#ifdef G_OS_WIN32
        for (char *p = posix_prefix; *p; ++p) if (*p == '\\') *p = '/';
#endif
        g_auto(GStrv) pieces = g_strsplit(template, "@BUNDLE_RESOURCES@", -1);
        g_autofree gchar *cache = g_strjoinv(posix_prefix, pieces);
        g_autofree gchar *existing = NULL;
        if (g_file_get_contents(cache_path, &existing, NULL, NULL) && !g_strcmp0(existing, cache)) {
            g_setenv("GDK_PIXBUF_MODULE_FILE", cache_path, TRUE);
            return;
        }
        if (g_file_set_contents(cache_path, cache, -1, NULL))
            g_setenv("GDK_PIXBUF_MODULE_FILE", cache_path, TRUE);
        return;
    }
#ifdef G_OS_WIN32
    /* Fallback for unpackaged dev trees: reuse existing cache without spawning,
     * and if generation is needed, invoke with CREATE_NO_WINDOW (zero flash). */
    g_autofree gchar *existing = NULL;
    gsize existing_len = 0;
    if (g_file_get_contents(cache_path, &existing, &existing_len, NULL) && existing_len > 64) {
        g_setenv("GDK_PIXBUF_MODULE_FILE", cache_path, TRUE);
        return;
    }
    g_autofree gchar *helper = g_build_filename(prefix, "bin", "gdk-pixbuf-query-loaders.exe", NULL);
    g_autofree gchar *modules = g_build_filename(prefix, "lib", "gdk-pixbuf-2.0", "2.10.0", "loaders", NULL);
    g_autofree gchar *generated = win_run_hidden_stdout(helper, modules);
    if (generated && g_file_set_contents(cache_path, generated, -1, NULL))
        g_setenv("GDK_PIXBUF_MODULE_FILE", cache_path, TRUE);
#endif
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
        replace(&app->settings.language, native_language_id(selected));
        windows_console_apply_ui_font(app);
        windows_console_native_language(app->settings.language);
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
    gtk_widget_set_size_request(ui.root, 340, -1);
    gtk_box_set_spacing(GTK_BOX(ui.root), 6);
    tio_ui_margins(ui.root, 12);
    GtkWidget *behavior_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(behavior_card, "settings-card");
    append(behavior_card, win_wave_mouse_preference(app));
    append(ui.root, behavior_card);
    windows_workspace_preferences(app, ui.root);
    GtkWidget *tools_title = tio_ui_label("Tools");
    gtk_label_set_xalign(GTK_LABEL(tools_title), 0);
    gtk_widget_add_css_class(tools_title, "settings-section-title");
    append(ui.root, tools_title);
    GtkWidget *tools_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(tools_card, "settings-card");
    win_bench_menu(tools_card, app);
    append(tools_card, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    append(tools_card, tio_release_ui_menu_button(app->window));
    append(ui.root, tools_card);
    app->theme = ui.theme; app->language = ui.language;
    tio_adaptive_dropdown_configure(app->theme, FALSE);
    tio_adaptive_dropdown_configure(app->language, FALSE);
    g_object_set_data(G_OBJECT(app->language), "user-content", GINT_TO_POINTER(1));
    g_signal_connect(app->theme, "notify::selected", G_CALLBACK(preferences_changed), app);
    g_signal_connect(app->language, "notify::selected", G_CALLBACK(preferences_changed), app);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 640);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), ui.root);
    return scroll;
}

/* Keep retro_theme.h palette state and its settings callback in this module. */
void windows_console_install_css(void)
{
    tio_workspace_install_css();
}
