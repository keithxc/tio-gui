/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include <string.h>

/* Keep one palette per display, including when the native console and a tool
 * window install their style from separate translation units. */
static inline void tio_retro_apply_palette(gboolean dark)
{
    GdkDisplay *display = gdk_display_get_default();
    if (!display) return;
    GtkCssProvider *palette = g_object_get_data(G_OBJECT(display), "tio-palette");
    if (!palette) {
        palette = gtk_css_provider_new();
        g_object_set_data_full(G_OBJECT(display), "tio-palette", palette, g_object_unref);
        gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(palette),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    gpointer mode = GINT_TO_POINTER(dark ? 2 : 1);
    if (g_object_get_data(G_OBJECT(palette), "tio-mode") == mode) return;
    g_object_set_data(G_OBJECT(palette), "tio-mode", mode);
    static const char light[] =
        "@define-color tio_base #F7F6F3;\n"
        "@define-color tio_card #FFFFFF;\n"
        "@define-color tio_ink #1B1C1E;\n"
        "@define-color tio_muted #585E66;\n"
        "@define-color tio_accent #3D596F;\n"
        "@define-color tio_on_accent #FFFFFF;\n"
        "@define-color tio_accent_hover #304B60;\n"
        "@define-color tio_focus #326B94;\n"
        "@define-color tio_live #197452;\n"
        "@define-color tio_retry #AA700E;\n"
        "@define-color tio_idle #848991;\n"
        "@define-color tio_error #973C3D;\n";
    static const char graphite[] =
        "@define-color tio_base #16181C;\n"
        "@define-color tio_card #1E2127;\n"
        "@define-color tio_ink #E8EBF0;\n"
        "@define-color tio_muted #AAB1BB;\n"
        "@define-color tio_accent #AEC5D7;\n"
        "@define-color tio_on_accent #15202A;\n"
        "@define-color tio_accent_hover #C4D8E6;\n"
        "@define-color tio_focus #A6CFEF;\n"
        "@define-color tio_live #63B992;\n"
        "@define-color tio_retry #DFAD57;\n"
        "@define-color tio_idle #858C95;\n"
        "@define-color tio_error #EEA6A4;\n";
    gtk_css_provider_load_from_string(palette, dark ? graphite : light);
}

static inline gboolean tio_retro_detect_system_dark(void)
{
    GtkSettings *settings = gtk_settings_get_default();
    if (!settings) return FALSE;
    gboolean prefer_dark = FALSE;
    g_object_get(settings, "gtk-application-prefer-dark-theme", &prefer_dark, NULL);
    if (prefer_dark) return TRUE;
    g_autofree gchar *theme_name = NULL;
    g_object_get(settings, "gtk-theme-name", &theme_name, NULL);
    if (theme_name) {
        g_autofree gchar *lower = g_ascii_strdown(theme_name, -1);
        if (strstr(lower, "dark") != NULL) return TRUE;
    }
    return FALSE;
}

/* Display-owned state is shared by every translation unit that installs CSS.
 * 0 follows GTK; 1/2 are explicit light/dark; 3/4 retain a native OS result. */
static inline void tio_retro_refresh_palette(void)
{
    GdkDisplay *display = gdk_display_get_default();
    if (!display) return;
    int mode = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(display), "tio-theme-preference"));
    tio_retro_apply_palette(mode ? mode == 2 || mode == 4 : tio_retro_detect_system_dark());
}

static inline void tio_retro_sync_palette(const char *theme_pref)
{
    GdkDisplay *display = gdk_display_get_default();
    if (!display) return;
    int mode = !g_strcmp0(theme_pref, "dark") ? 2 : !g_strcmp0(theme_pref, "light") ? 1 : 0;
    g_object_set_data(G_OBJECT(display), "tio-theme-preference", GINT_TO_POINTER(mode));
    tio_retro_refresh_palette();
}

static inline void tio_retro_sync_native_palette(gboolean dark)
{
    GdkDisplay *display = gdk_display_get_default();
    if (!display) return;
    g_object_set_data(G_OBJECT(display), "tio-theme-preference", GINT_TO_POINTER(dark ? 4 : 3));
    tio_retro_refresh_palette();
}

static inline void tio_retro_settings_theme_notify(GObject *obj, GParamSpec *pspec, gpointer data)
{
    (void)obj; (void)pspec; (void)data;
    tio_retro_refresh_palette();
}
static inline void tio_retro_install_css(void)
{
    GdkDisplay *display = gdk_display_get_default();
    if (!display || g_object_get_data(G_OBJECT(display), "tio-widget-style")) return;
    GtkSettings *settings = gtk_settings_get_default();
    if (settings) {
        g_signal_connect(settings, "notify::gtk-application-prefer-dark-theme",
                         G_CALLBACK(tio_retro_settings_theme_notify), NULL);
        g_signal_connect(settings, "notify::gtk-theme-name",
                         G_CALLBACK(tio_retro_settings_theme_notify), NULL);
    }
    tio_retro_refresh_palette();
    static const char *const chunks[] = {
        "@define-color tio_hairline alpha(@tio_ink, 0.13);\n"
        "@define-color tio_tone alpha(@tio_ink, 0.065);\n"
        "@define-color tio_hover alpha(@tio_ink, 0.12);\n"
        "@define-color tio_selected alpha(@tio_ink, 0.17);\n",
        "window, window.background {\n"
        "  background: @tio_base;\n"
        "  color: @tio_ink;\n"
        "}\n"
        "window.tio-workspace.csd { border-radius: 10px; }\n"
        "window.tio-workspace.maximized, window.tio-workspace.fullscreen { border-radius: 0; }\n"
        ".tio-hidden-titlebar { min-width: 0; min-height: 0; margin: 0; padding: 0; border: 0; background: none; box-shadow: none; }\n"
        "window.tio-unified notebook > header.top {\n"
        "  min-height: 36px;\n"
        "  padding: 0 8px;\n"
        "  border-bottom: 1px solid @tio_hairline;\n"
        "  background: @tio_base;\n"
        "  box-shadow: none;\n"
        "}\n"
        "window.tio-unified notebook > header.top tab {\n"
        "  min-height: 26px; margin: 4px 2px; padding: 0 6px 0 12px; border: none;\n"
        "  border-radius: 8px; background: none; color: @tio_muted; box-shadow: none;\n"
        "}\n"
        "window.tio-unified notebook > header.top tab:hover { background: @tio_tone; color: @tio_ink; }\n"
        "window.tio-unified notebook > header.top tab:checked {\n"
        "  background: @tio_card; color: @tio_ink;\n"
        "  box-shadow: inset 0 -1px alpha(@tio_ink, 0.32); font-weight: 600;\n"
        "}\n"
        "window.tio-unified notebook > header.top button {\n"
        "  background: none; min-width: 22px; min-height: 24px; padding: 0 7px; border: none; box-shadow: none;\n"
        "}\n"
        "window.tio-unified notebook > header.top button:hover { background: @tio_hover; }\n"
        "window.tio-unified notebook > header.top tab button {\n"
        "  min-width: 18px; min-height: 18px; margin: 0; padding: 0; color: @tio_muted; border-radius: 5px;\n"
        "}\n"
        "window notebook > stack { background: transparent; }\n",
        "window button {\n"
        "  min-height: 26px; min-width: 16px; padding: 1px 10px;\n"
        "  border: 0; border-radius: 6px; box-shadow: none;\n"
        "  background: @tio_tone; color: @tio_ink; text-shadow: none;\n"
        "}\n"
        "window button.flat, window button.image-button { background: transparent; }\n"
        "window button:hover { background: @tio_hover; }\n"
        "window button:checked, window button:active { background: @tio_selected; }\n"
        "window button:focus-visible, window checkbutton:focus-visible,\n"
        "window entry:focus-within, window spinbutton:focus-within, window searchentry:focus-within {\n"
        "  outline: 2px solid @tio_focus; outline-offset: -2px;\n"
        "}\n"
        "window button.connect-button, window button.tio-send-button, window button.tio-primary, window button.suggested-action {\n"
        "  min-width: 52px; padding: 1px 14px; font-weight: 600; background: @tio_accent; color: @tio_on_accent;\n"
        "}\n"
        "window button.connect-button:hover, window button.tio-send-button:hover, window button.tio-primary:hover,\n"
        "window button.suggested-action:hover { background: @tio_accent_hover; }\n"
        "window button.connect-button:focus-visible, window button.tio-send-button:focus-visible,\n"
        "window button.suggested-action:focus-visible, window button.tio-primary:focus-visible { outline-color: @tio_on_accent; }\n"
        "window button.destructive-action:not(.connect-button) { color: @tio_error; background: alpha(@tio_error, 0.09); }\n"
        "window button:disabled, window entry:disabled { opacity: 0.56; }\n"
        "window button.tio-macro-key, window button.tio-hex-latch {\n"
        "  min-height: 23px; padding: 0 10px; border-radius: 8px; font-size: 0.9em;\n"
        "  font-family: monospace; font-weight: 600; background: @tio_tone; color: @tio_ink;\n"
        "}\n"
        "window button.tio-macro-key:hover, window button.tio-hex-latch:hover { background: @tio_hover; }\n"
        "window button.tio-hex-latch:checked { background: @tio_selected; box-shadow: inset 0 -1px @tio_muted; }\n",
        "window entry, window spinbutton, window searchentry {\n"
        "  min-height: 26px; border: 1px solid @tio_hairline; border-radius: 6px;\n"
        "  padding: 0 7px; background: @tio_card; color: @tio_ink; box-shadow: none;\n"
        "}\n"
        "window spinbutton { padding: 0; }\n"
        "window spinbutton > text { padding: 0 6px; }\n"
        "window spinbutton > button { min-height: 24px; padding: 0 5px; background: transparent; }\n"
        "window spinbutton > button:hover { background: @tio_hover; }\n"
        "window textview, window textview text { background-color: @tio_card; color: @tio_ink; }\n"
        "window checkbutton > check {\n"
        "  border: 1px solid alpha(@tio_ink, 0.34); border-radius: 4px; box-shadow: none; background: @tio_card;\n"
        "}\n"
        "window checkbutton > check:checked { background: @tio_ink; color: @tio_card; }\n"
        ".tio-panel-strip { background: @tio_card; border-radius: 8px; padding: 4px 8px; }\n"
        "window .tio-divider { min-width: 1px; margin: 5px 2px; background: @tio_hairline; }\n"
        ".tio-status-led { min-width: 7px; min-height: 7px; border-radius: 100%; background: @tio_idle; }\n"
        ".tio-status-led.is-live { background: @tio_live; }\n"
        ".tio-status-led.is-reconnecting { background: @tio_retry; }\n"
        ".session-status, .tabular-nums, .tio-rate { font-family: monospace; font-variant-numeric: tabular-nums; }\n"
        ".session-status { font-size: 0.9em; color: @tio_muted; }\n"
        "window .dim-label, .settings-hint, .tio-caption { color: @tio_muted; opacity: 1; }\n"
        ".terminal-frame {\n"
        "  background: #0F1114; border: 1px solid @tio_hairline;\n"
        "  border-radius: 8px; padding: 4px;\n"
        "}\n"
        "window textview.highlight-view, window textview.highlight-view text {\n"
        "  background: #0F1114; color: #E8EBF0;\n"
        "}\n"
        "window .tio-composer { background: @tio_card; border: 1px solid @tio_hairline; border-radius: 8px; padding: 2px; }\n"
        "window .tio-composer > entry { border: none; background: transparent; }\n"
        "window .tio-composer > dropdown > button { background: transparent; border-radius: 4px; }\n"
        "window .tio-composer > dropdown > button:hover { background: @tio_hover; }\n",
        ".tio-card, .settings-card {\n"
        "  border: 1px solid @tio_hairline; border-radius: 8px; background: @tio_card; padding: 12px;\n"
        "}\n"
        ".tio-section-title, .settings-section-title { color: @tio_ink; font-weight: 600; }\n"
        ".settings-title { font-size: 1.15em; font-weight: 600; }\n"
        ".settings-version { color: @tio_ink; font-family: monospace; }\n"
        ".session-settings { padding: 3px 0; }\n"
        ".settings-switcher button { min-width: 0; padding: 1px 9px; background: transparent; border-radius: 6px; }\n"
        ".settings-switcher button:hover { background: @tio_tone; }\n"
        ".settings-switcher button:checked { background: @tio_selected; color: @tio_ink; font-weight: 600; }\n"
        ".scroll-bottom { margin: 10px; border-radius: 8px; }\n"
        "popover > contents { border: 1px solid @tio_hairline; border-radius: 8px; background: @tio_card; color: @tio_ink; }\n"
        "popover .menu-item { min-height: 26px; padding: 3px 10px; }\n"
        "scrollbar slider { background-color: alpha(@tio_ink, 0.28); border-radius: 5px; }\n"
        "scrollbar slider:hover { background-color: alpha(@tio_ink, 0.46); }\n",
#ifdef G_OS_WIN32
        "window textview.highlight-view { font-family: monospace, \"Noto Sans SC\"; }",
#endif
        NULL
    };
    g_autofree gchar *css = g_strjoinv("\n", (gchar **)chunks);
    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(provider, css);
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    g_object_set_data_full(G_OBJECT(display), "tio-widget-style", provider, g_object_unref);
}
