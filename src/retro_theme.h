/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include <string.h>
#include "ui_adaptive_metrics.h"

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
        "@define-color tio_base #EFECE5;\n"
        "@define-color tio_chassis_top #F4F1EA;\n"
        "@define-color tio_chassis_bottom #E6E0D5;\n"
        "@define-color tio_deck_top #E9E4DA;\n"
        "@define-color tio_deck_bottom #DCD5C8;\n"
        "@define-color tio_seam #C3BAAC;\n"
        "@define-color tio_card_border #C3BAAC;\n"
        "@define-color tio_glint rgba(255, 255, 255, 0.82);\n"
        "@define-color tio_card #F7F4ED;\n"
        "@define-color tio_ink #28231D;\n"
        "@define-color tio_muted #625A4F;\n"
        "@define-color tio_key_top #FFFCF6;\n"
        "@define-color tio_key_bottom #EAE3D7;\n"
        "@define-color tio_key_hover_top #FFFFFF;\n"
        "@define-color tio_key_hover_bottom #F4EEE3;\n"
        "@define-color tio_key_active #DDD4C5;\n"
        "@define-color tio_key_border #BDB2A1;\n"
        "@define-color tio_key_skirt #A29785;\n"
        "@define-color tio_key_glint rgba(255, 255, 255, 0.94);\n"
        "@define-color tio_shadow rgba(47, 34, 19, 0.18);\n"
        "@define-color tio_well #FCFAF5;\n"
        "@define-color tio_well_border #B5AA98;\n"
        "@define-color tio_well_shadow rgba(47, 34, 19, 0.18);\n"
        "@define-color tio_accent #F06936;\n"
        "@define-color tio_accent_bottom #E85D2A;\n"
        "@define-color tio_accent_hover #FF8B4D;\n"
        "@define-color tio_accent_pressed #DF642B;\n"
        "@define-color tio_accent_border #AB451B;\n"
        "@define-color tio_on_accent #28180D;\n"
        "@define-color tio_focus #9A3D17;\n"
        "@define-color tio_live #25965D;\n"
        "@define-color tio_live_bottom #12683E;\n"
        "@define-color tio_live_glow rgba(37, 150, 93, 0.30);\n"
        "@define-color tio_retry #E5A52C;\n"
        "@define-color tio_retry_bottom #D59524;\n"
        "@define-color tio_retry_glow rgba(229, 165, 44, 0.30);\n"
        "@define-color tio_idle #978B78;\n"
        "@define-color tio_error #9E3428;\n"
        "@define-color tio_bezel #282521;\n"
        "@define-color tio_bezel_lip #FFF9ED;\n"
        "@define-color tio_screen #0F1114;\n"
        "@define-color tio_screen_ink #E8EBF0;\n";
    static const char graphite[] =
        "@define-color tio_base #232321;\n"
        "@define-color tio_chassis_top #30302C;\n"
        "@define-color tio_chassis_bottom #20211F;\n"
        "@define-color tio_deck_top #292A26;\n"
        "@define-color tio_deck_bottom #1C1D1B;\n"
        "@define-color tio_seam #111310;\n"
        "@define-color tio_card_border #46483F;\n"
        "@define-color tio_glint rgba(255, 246, 225, 0.10);\n"
        "@define-color tio_card #2E2F2A;\n"
        "@define-color tio_ink #F1ECE0;\n"
        "@define-color tio_muted #BCB5A7;\n"
        "@define-color tio_key_top #45463F;\n"
        "@define-color tio_key_bottom #33352F;\n"
        "@define-color tio_key_hover_top #51534A;\n"
        "@define-color tio_key_hover_bottom #3D3F37;\n"
        "@define-color tio_key_active #24261F;\n"
        "@define-color tio_key_border #626456;\n"
        "@define-color tio_key_skirt #626456;\n"
        "@define-color tio_key_glint rgba(255, 246, 225, 0.16);\n"
        "@define-color tio_shadow rgba(0, 0, 0, 0.40);\n"
        "@define-color tio_well #1B1D19;\n"
        "@define-color tio_well_border #626456;\n"
        "@define-color tio_well_shadow rgba(0, 0, 0, 0.42);\n"
        "@define-color tio_accent #F06936;\n"
        "@define-color tio_accent_bottom #E85D2A;\n"
        "@define-color tio_accent_hover #FF9C62;\n"
        "@define-color tio_accent_pressed #DA622A;\n"
        "@define-color tio_accent_border #BA5428;\n"
        "@define-color tio_on_accent #28180D;\n"
        "@define-color tio_focus #FFAF74;\n"
        "@define-color tio_live #48C780;\n"
        "@define-color tio_live_bottom #218752;\n"
        "@define-color tio_live_glow rgba(72, 199, 128, 0.32);\n"
        "@define-color tio_retry #F5BB48;\n"
        "@define-color tio_retry_bottom #DFA135;\n"
        "@define-color tio_retry_glow rgba(245, 187, 72, 0.30);\n"
        "@define-color tio_idle #686B5F;\n"
        "@define-color tio_error #FFA58D;\n"
        "@define-color tio_bezel #10130F;\n"
        "@define-color tio_bezel_lip #515247;\n"
        "@define-color tio_screen #0F1114;\n"
        "@define-color tio_screen_ink #E8EBF0;\n";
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
    if (!display) return;
    if (g_object_get_data(G_OBJECT(display), "tio-widget-style")) {
        tio_ui_adaptive_metrics_install(display);
        return;
    }
    GtkSettings *settings = gtk_settings_get_default();
    if (settings) {
        g_signal_connect(settings, "notify::gtk-application-prefer-dark-theme",
                         G_CALLBACK(tio_retro_settings_theme_notify), NULL);
        g_signal_connect(settings, "notify::gtk-theme-name",
                         G_CALLBACK(tio_retro_settings_theme_notify), NULL);
    }
    tio_retro_refresh_palette();
    /* Text dimensions come from the runtime Pango provider installed below. */
    static const char *const chunks[] = {
        /* Chassis and the existing unified notebook chrome. */
        "@define-color tio_hairline alpha(@tio_ink, 0.16);\n"
        "@define-color tio_tone alpha(@tio_ink, 0.065);\n"
        "@define-color tio_hover alpha(@tio_ink, 0.12);\n"
        "@define-color tio_selected alpha(@tio_accent, 0.18);\n"
        "window, window.background {\n"
        "  background-color: @tio_base;\n"
        "  background-image: linear-gradient(to bottom, @tio_chassis_top, @tio_chassis_bottom);\n"
        "  color: @tio_ink;\n"
        "}\n"
        "window.csd, window.csd.dialog.message { border-radius: 10px; }\n"
        "window.csd > headerbar, window.csd headerbar.titlebar { border-radius: 10px 10px 0 0; }\n"
        "window.csd .dialog-action-area { border-radius: 0 0 10px 10px; }\n"
        "window.csd.maximized, window.csd.fullscreen, window.csd.tiled,\n"
        "window.csd.tiled-top, window.csd.tiled-left, window.csd.tiled-right, window.csd.tiled-bottom,\n"
        "window.csd.maximized > headerbar, window.csd.fullscreen > headerbar, window.csd.tiled > headerbar,\n"
        "window.csd.maximized .dialog-action-area, window.csd.fullscreen .dialog-action-area, window.csd.tiled .dialog-action-area {\n"
        "  border-radius: 0;\n"
        "}\n"
        ".tio-hidden-titlebar { min-width: 0; min-height: 0; margin: 0; padding: 0; border: 0; background: none; box-shadow: none; }\n"
        "window headerbar, window.tio-unified notebook > header.top {\n"
        "  background: linear-gradient(to bottom, @tio_deck_top, @tio_deck_bottom);\n"
        "  color: @tio_ink; border-bottom: 1px solid @tio_seam;\n"
        "  box-shadow: inset 0 1px @tio_glint, 0 1px @tio_glint;\n"
        "}\n"
        "window.tio-unified notebook > header.top { padding-left: 10px; padding-right: 10px; }\n"
        "window.tio-unified notebook > header.top tab {\n"
        "  margin-left: 3px; margin-right: 3px; padding-left: 12px; padding-right: 6px;\n"
        "  border: 1px solid transparent; border-radius: 7px;\n"
        "  background: alpha(@tio_seam, 0.24); color: @tio_muted;\n"
        "  box-shadow: inset 0 1px 1px alpha(@tio_well_shadow, 0.55);\n"
        "}\n"
        "window.tio-unified notebook > header.top tab:hover { background: @tio_tone; color: @tio_ink; }\n"
        "window.tio-unified notebook > header.top tab:checked {\n"
        "  background: linear-gradient(to bottom, @tio_key_top, @tio_card);\n"
        "  color: @tio_ink; border-color: @tio_key_border; font-weight: 600;\n"
        "  box-shadow: inset 0 2px @tio_accent, inset 0 -1px @tio_glint, 0 1px 2px alpha(@tio_shadow, 0.70);\n"
        "}\n"
        "window notebook > stack { background: transparent; }\n",
        /* Tactile Braun keycaps with balanced horizontal breathing room (~2.2:1). */
        "window button {\n"
        "  min-width: 20px; padding-left: 12px; padding-right: 12px; font-weight: 500;\n"
        "  border: 1px solid @tio_key_border; border-bottom-color: @tio_key_skirt; border-radius: 6px;\n"
        "  background: linear-gradient(to bottom, @tio_key_top, @tio_key_bottom);\n"
        "  color: @tio_ink; text-shadow: none;\n"
        "  box-shadow: inset 0 1px @tio_key_glint, inset 0 -1px alpha(@tio_shadow, 0.14), 0 1px 1px alpha(@tio_shadow, 0.55);\n"
        "}\n"
        "window button:hover:not(:disabled) {\n"
        "  background: linear-gradient(to bottom, @tio_key_hover_top, @tio_key_hover_bottom);\n"
        "}\n"
        "window button:checked:not(:disabled), window button:active:not(:disabled) {\n"
        "  background: @tio_key_active; box-shadow: inset 0 1px 3px @tio_well_shadow;\n"
        "}\n"
        "window button.toggle:checked:not(:disabled) {\n"
        "  border-color: @tio_accent_border; color: @tio_ink;\n"
        "  background: linear-gradient(to bottom, @tio_key_active, @tio_key_bottom);\n"
        "  box-shadow: inset 0 -2px @tio_accent, inset 0 1px 2px @tio_well_shadow;\n"
        "}\n"
        "window dropdown > button, window menubutton > button { padding-left: 11px; padding-right: 9px; }\n"
        "window button.image-button, window menubutton.image-button > button, window menubutton.tio-overflow > button {\n"
        "  min-width: 16px; padding-left: 7px; padding-right: 7px;\n"
        "}\n"
        "window button.flat { background: transparent; border-color: transparent; box-shadow: none; }\n"
        "window button.flat:hover:not(:disabled) { background: @tio_hover; }\n"
        "window button.flat:checked:not(:disabled) {\n"
        "  background: @tio_selected; box-shadow: inset 0 -2px @tio_accent;\n"
        "}\n"
        "window button.tio-macro-key, window button.tio-hex-latch {\n"
        "  padding-left: 12px; padding-right: 12px; border-radius: 6px;\n"
        "  font-family: monospace; font-weight: 600;\n"
        "}\n"
        "window button.tio-hex-latch:checked:not(:disabled) {\n"
        "  background: linear-gradient(to bottom, @tio_retry, @tio_retry_bottom);\n"
        "  color: @tio_on_accent; border-color: @tio_retry_bottom;\n"
        "  box-shadow: inset 0 1px @tio_key_glint, inset 0 -1px alpha(@tio_on_accent, 0.25);\n"
        "}\n"
        "window.tio-unified notebook > header.top .tio-header-actions > button,\n"
        "window.tio-unified notebook > header.top .tio-header-actions > menubutton > button,\n"
        "window.tio-unified notebook > header.top tab button {\n"
        "  min-width: 16px; padding-left: 7px; padding-right: 7px; border-radius: 6px;\n"
        "  background: transparent; border-color: transparent; box-shadow: none;\n"
        "}\n"
        "window.tio-unified notebook > header.top .tio-header-actions > menubutton > button { padding-left: 10px; padding-right: 8px; }\n"
        "window.tio-unified notebook > header.top .tio-header-actions > button:hover:not(:disabled),\n"
        "window.tio-unified notebook > header.top .tio-header-actions > menubutton > button:hover:not(:disabled),\n"
        "window.tio-unified notebook > header.top tab button:hover:not(:disabled) {\n"
        "  background: linear-gradient(to bottom, @tio_key_top, @tio_key_bottom);\n"
        "  border-color: @tio_key_border; box-shadow: inset 0 1px @tio_key_glint;\n"
        "}\n"
        "window.tio-unified notebook > header.top .tio-header-actions > button:checked:not(:disabled),\n"
        "window.tio-unified notebook > header.top .tio-header-actions > menubutton > button:checked:not(:disabled) {\n"
        "  background: @tio_key_active; border-color: @tio_key_border; box-shadow: inset 0 1px 2px @tio_well_shadow;\n"
        "}\n"
        "window headerbar windowcontrols { margin: 0; padding: 0; }\n"
        "window headerbar windowcontrols > button {\n"
        "  min-width: 26px; min-height: 26px; padding: 0; margin: 0; border-radius: 6px;\n"
        "  border: 1px solid transparent; background: transparent; box-shadow: none;\n"
        "}\n"
        "window headerbar windowcontrols > button:hover:not(:disabled) { background: @tio_hover; border-color: @tio_hairline; }\n"
        "window headerbar windowcontrols > button.close:hover:not(:disabled) { background: alpha(@tio_error, 0.16); color: @tio_error; }\n"
        "window.tio-unified notebook > header.top tab button, window.tio-unified notebook > header.top tab button.flat:last-child {\n"
        "  min-width: 20px; margin: 0 0 0 4px; padding: 0 2px;\n"
        "  color: @tio_muted; border-radius: 4px;\n"
        "}\n",
        /* Braun orange action caps use dark legends for contrast in both palettes. */
        "window button.connect-button, window button.tio-send-button, window button.tio-primary, window button.suggested-action {\n"
        "  min-width: 44px; padding-left: 15px; padding-right: 15px; font-weight: 600;\n"
        "  background: linear-gradient(to bottom, @tio_accent, @tio_accent_bottom);\n"
        "  color: @tio_on_accent; border-color: @tio_accent_border;\n"
        "  box-shadow: inset 0 1px rgba(255, 255, 255, 0.50), inset 0 -1px alpha(@tio_accent_border, 0.45), 0 1px 1px @tio_shadow;\n"
        "}\n"
        "window button.connect-button:hover:not(:disabled), window button.tio-send-button:hover:not(:disabled),\n"
        "window button.tio-primary:hover:not(:disabled), window button.suggested-action:hover:not(:disabled) {\n"
        "  background: linear-gradient(to bottom, @tio_accent_hover, @tio_accent_bottom);\n"
        "}\n"
        "window button.connect-button:active:not(:disabled), window button.tio-send-button:active:not(:disabled),\n"
        "window button.tio-primary:active:not(:disabled), window button.suggested-action:active:not(:disabled) {\n"
        "  background: @tio_accent_pressed; box-shadow: inset 0 1px 3px alpha(@tio_on_accent, 0.35);\n"
        "}\n"
        "window button.destructive-action:not(.connect-button) {\n"
        "  color: @tio_error; background: linear-gradient(to bottom, @tio_key_top, @tio_key_bottom);\n"
        "  border-color: alpha(@tio_error, 0.65);\n"
        "}\n"
        "window button.destructive-action:not(.connect-button):hover:not(:disabled) { background: alpha(@tio_error, 0.12); }\n",
        /* Recessed input wells and actual GTK button/check/switch CSS nodes. */
        "window entry, window spinbutton, window searchentry {\n"
        "  padding-left: 10px; padding-right: 10px; border: 1px solid @tio_well_border; border-radius: 6px;\n"
        "  background: @tio_well; color: @tio_ink; box-shadow: inset 0 1px 2px alpha(@tio_well_shadow, 0.72);\n"
        "}\n"
        "window entry > text > placeholder, window searchentry > text > placeholder { color: @tio_muted; }\n"
        "window entry.error, window searchentry.error { border-color: @tio_error; }\n"
        "window spinbutton { padding: 0; }\n"
        "window spinbutton > text { padding-left: 9px; padding-right: 9px; }\n"
        "window spinbutton > button, window spinbutton > button.image-button { min-width: 16px; padding-left: 5px; padding-right: 5px; border: none; background: transparent; box-shadow: none; }\n"
        "window spinbutton > button:hover:not(:disabled) { background: @tio_hover; }\n"
        "window spinbutton > button:active:not(:disabled) { background: @tio_tone; box-shadow: inset 0 1px 2px @tio_well_shadow; }\n"
        "window textview, window textview text { background-color: @tio_well; color: @tio_ink; }\n"
        "scrolledwindow.tio-well-frame { border: 1px solid @tio_well_border; border-radius: 6px; background: @tio_well; box-shadow: inset 0 1px 2px alpha(@tio_well_shadow, 0.72); }\n"
        "window checkbutton { border-spacing: 7px; color: @tio_ink; }\n"
        "window checkbutton > check, window checkbutton > radio {\n"
        "  min-width: 16px; min-height: 16px; border: 1px solid @tio_well_border;\n"
        "  border-radius: 4px; background: @tio_well; color: @tio_ink;\n"
        "  box-shadow: inset 0 1px 2px alpha(@tio_well_shadow, 0.72);\n"
        "}\n"
        "window checkbutton > radio { border-radius: 50%; }\n"
        "window checkbutton > check:checked, window checkbutton > check:indeterminate, window checkbutton > radio:checked {\n"
        "  background: linear-gradient(to bottom, @tio_accent, @tio_accent_bottom);\n"
        "  color: @tio_on_accent; border-color: @tio_accent_border; box-shadow: inset 0 1px rgba(255, 255, 255, 0.45);\n"
        "}\n"
        "window switch { background: @tio_key_active; border: 1px solid @tio_well_border; border-radius: 16px; color: @tio_muted; box-shadow: inset 0 1px 2px @tio_well_shadow; }\n"
        "window switch:checked { background: @tio_accent_bottom; color: @tio_on_accent; border-color: @tio_accent_border; }\n"
        "window switch slider { background: linear-gradient(to bottom, @tio_key_top, @tio_key_bottom); border: 1px solid @tio_key_border; border-radius: 50%; box-shadow: inset 0 1px @tio_key_glint, 0 1px 2px @tio_shadow; }\n",
        /* Inset instrument screen: native TextView and VTE use the same dark well. */
        ".terminal-frame {\n"
        "  background: @tio_screen; border: 1px solid @tio_bezel; border-radius: 10px; padding: 2px;\n"
        "  box-shadow: 0 1px @tio_bezel_lip, 0 -1px @tio_seam, inset 0 2px 4px rgba(0, 0, 0, 0.55);\n"
        "}\n"
        "window textview.highlight-view, window textview.highlight-view text, .terminal-frame terminal {\n"
        "  background-color: @tio_screen; color: @tio_screen_ink;\n"
        "}\n"
        ".tio-status-led {\n"
        "  min-width: 7px; min-height: 7px; margin-left: 2px; border: 1px solid alpha(@tio_bezel, 0.80); border-radius: 100%;\n"
        "  background: radial-gradient(circle at 35% 30%, shade(@tio_idle, 1.15), @tio_idle 65%, shade(@tio_idle, 0.75));\n"
        "  box-shadow: inset 0 1px 1px rgba(0, 0, 0, 0.35), 0 1px @tio_glint;\n"
        "}\n"
        ".tio-status-led.is-live {\n"
        "  background: radial-gradient(circle at 35% 30%, #B3F6C8, @tio_live 55%, @tio_live_bottom);\n"
        "  border-color: @tio_live_bottom; box-shadow: 0 0 4px @tio_live_glow, inset 0 1px 1px rgba(255, 255, 255, 0.50);\n"
        "}\n"
        ".tio-status-led.is-reconnecting {\n"
        "  background: radial-gradient(circle at 35% 30%, #FFF2BD, @tio_retry 55%, @tio_retry_bottom);\n"
        "  border-color: @tio_retry_bottom; box-shadow: 0 0 4px @tio_retry_glow, inset 0 1px 1px rgba(255, 255, 255, 0.50);\n"
        "}\n"
        ".session-status, .tabular-nums, .tio-rate { font-family: monospace; font-variant-numeric: tabular-nums; }\n"
        ".session-status { font-size: 0.9em; color: @tio_muted; }\n"
        "window .dim-label, .settings-hint, .tio-caption { color: @tio_muted; opacity: 1; }\n",
        /* Etched panels, composer, settings, dialogs and concentric popovers. */
        ".tio-panel-strip {\n"
        "  background: linear-gradient(to bottom, @tio_card, @tio_base);\n"
        "  border: 1px solid @tio_card_border; border-radius: 10px;\n"
        "  box-shadow: inset 0 1px @tio_glint, 0 1px @tio_glint;\n"
        "}\n"
        "window tioadaptivebar.tio-panel-strip, window tioadaptivebar.tio-composer {\n"
        "  background: transparent; border: none; border-radius: 0; box-shadow: none;\n"
        "}\n"
        ".tio-telemetry { padding-left: 6px; padding-right: 6px; color: @tio_muted; }\n"
        "window .tio-divider { min-width: 1px; margin: 5px 4px; background: @tio_seam; box-shadow: 1px 0 @tio_glint; }\n"
        "popover .tio-divider { min-width: 0; min-height: 0; margin: 0; padding: 0; background: transparent; box-shadow: none; }\n"
        "window .tio-composer > dropdown > button, window .tio-composer > button, window .tio-composer > menubutton > button { border-radius: 6px; }\n"
        ".tio-card, .settings-card {\n"
        "  border: 1px solid @tio_card_border; border-radius: 10px; padding: 12px;\n"
        "  background: linear-gradient(to bottom, @tio_card, @tio_base);\n"
        "  box-shadow: inset 0 1px @tio_glint, 0 1px 2px alpha(@tio_shadow, 0.45);\n"
        "}\n"
        "window separator { background-color: @tio_hairline; }\n"
        ".tio-section-title, .settings-section-title { color: @tio_muted; font-weight: 600; margin-top: 6px; padding: 0 2px; }\n"
        ".settings-title { font-size: 1.2em; font-weight: 700; color: @tio_ink; margin-bottom: 2px; }\n"
        ".settings-version { color: @tio_focus; font-family: monospace; font-weight: 600; }\n"
        ".session-settings { padding: 4px 0; }\n"
        ".settings-switcher button { min-width: 0; padding-left: 12px; padding-right: 12px; border-radius: 6px; }\n"
        ".settings-switcher button:checked:not(:disabled) {\n"
        "  background: linear-gradient(to bottom, @tio_key_active, @tio_key_bottom);\n"
        "  color: @tio_ink; border-color: @tio_key_border; font-weight: 600;\n"
        "  box-shadow: inset 0 -2px @tio_accent, inset 0 1px 2px @tio_well_shadow;\n"
        "}\n"
        ".scroll-bottom { margin: 12px; border-radius: 999px; padding-left: 14px; padding-right: 14px; }\n"
        "popover > contents {\n"
        "  border: 1px solid @tio_key_border; border-radius: 12px; padding: 6px;\n"
        "  background: linear-gradient(to bottom, @tio_card, @tio_base); color: @tio_ink;\n"
        "  box-shadow: inset 0 1px @tio_glint, 0 10px 28px @tio_shadow, 0 2px 6px alpha(@tio_shadow, 0.45);\n"
        "}\n"
        "popover .menu-item { padding-left: 12px; padding-right: 12px; border-radius: 7px; color: @tio_ink; }\n"
        "popover modelbutton, popover listview, popover listview row { background: transparent; color: @tio_ink; }\n"
        "popover modelbutton { padding-left: 12px; padding-right: 12px; border-radius: 7px; }\n"
        "popover listview row { padding: 6px 10px; border-radius: 7px; }\n"
        "popover modelbutton:hover, popover listview row:hover { background: @tio_hover; }\n"
        "popover modelbutton:selected, popover listview row:selected { background: @tio_selected; color: @tio_ink; }\n"
        "window searchbar > revealer > box { padding: 0; border: none; background: transparent; box-shadow: none; }\n"
        "window .dialog-action-area { background: @tio_base; border-top: 1px solid @tio_seam; box-shadow: inset 0 1px @tio_glint; }\n"
        "scrollbar { background: transparent; }\n"
        "scrollbar slider { background-color: alpha(@tio_ink, 0.32); border-radius: 5px; }\n"
        "scrollbar slider:hover { background-color: alpha(@tio_ink, 0.50); }\n",
        /* Keep disabled legends readable and keyboard focus distinct from key bevels. */
        "window button:disabled, window dropdown:disabled > button, window entry:disabled,\n"
        "window spinbutton:disabled, window searchentry:disabled {\n"
        "  opacity: 1; color: @tio_muted; background: @tio_base;\n"
        "  border-color: @tio_hairline; box-shadow: inset 0 1px alpha(@tio_glint, 0.45); text-shadow: none;\n"
        "}\n"
        "window button:disabled label, window dropdown:disabled label, window entry:disabled text,\n"
        "window spinbutton:disabled text, window checkbutton:disabled, window checkbutton:disabled label,\n"
        "popover modelbutton:disabled, popover .menu-item:disabled { opacity: 1; color: @tio_muted; }\n"
        "window checkbutton > check:disabled, window checkbutton > radio:disabled,\n"
        "window switch:disabled, window switch:disabled slider { opacity: 1; color: @tio_muted; background: @tio_base; border-color: @tio_hairline; box-shadow: none; }\n"
        "window checkbutton > check:checked:disabled, window checkbutton > check:indeterminate:disabled,\n"
        "window checkbutton > radio:checked:disabled { background: @tio_key_active; color: @tio_muted; }\n"
        "window button:focus-visible, window checkbutton:focus-visible,\n"
        "window switch:focus-visible, window dropdown:focus-visible,\n"
        "window entry:focus-within, window spinbutton:focus-within, window searchentry:focus-within {\n"
        "  outline: 2px solid @tio_focus; outline-offset: -2px;\n"
        "}\n"
        "window button.connect-button:focus-visible, window button.tio-send-button:focus-visible,\n"
        "window button.suggested-action:focus-visible, window button.tio-primary:focus-visible,\n"
        "window button.tio-hex-latch:checked:focus-visible { outline-color: @tio_on_accent; }\n",
#ifdef G_OS_WIN32
        "window textview.highlight-view, window textview.highlight-view text, .monospace, .tio-macro-key, .tio-hex-latch, .session-status, .tabular-nums, .tio-rate, .tio-telemetry, .settings-version { font-family: \"Cascadia Mono\", \"Consolas\", \"Microsoft YaHei UI\", \"Noto Sans SC\", monospace; }",
#endif
        NULL
    };
    g_autofree gchar *css = g_strjoinv("\n", (gchar **)chunks);
    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(provider, css);
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    g_object_set_data_full(G_OBJECT(display), "tio-widget-style", provider, g_object_unref);
    tio_ui_adaptive_metrics_install(display);
}
