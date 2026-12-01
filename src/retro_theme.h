/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

/* Dieter Rams / Braun Hardware Lab Bench Retro-Skeuomorphic Theme for GTK4.
 * Uses global @define-color tokens on a dedicated palette CssProvider so Light
 * ("Warm Ceramic Lab Bench") and Dark ("Anodized Charcoal Chassis") seamlessly
 * style the main workspace, popovers, analyzer, and dialogs across all platforms. */

static inline GtkCssProvider **tio_retro_palette_slot(void)
{
    static GtkCssProvider *provider = NULL;
    return &provider;
}

static inline void tio_retro_apply_palette(gboolean dark)
{
    static int last_dark = -1;
    GdkDisplay *display = gdk_display_get_default();
    if (!display) return;
    GtkCssProvider **slot = tio_retro_palette_slot();
    if (!*slot) {
        *slot = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            display, GTK_STYLE_PROVIDER(*slot), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    } else if (last_dark == (int)dark) return;
    last_dark = (int)dark;
    static const char *light_palette =
        "@define-color tio_chassis_top #F4F1EA;\n"
        "@define-color tio_chassis_bot #E9E4DA;\n"
        "@define-color tio_chassis_bg #EFECE5;\n"
        "@define-color tio_deck_top #E7E2D8;\n"
        "@define-color tio_deck_bot #DCD6CA;\n"
        "@define-color tio_deck_seam #C5BEB0;\n"
        "@define-color tio_deck_sheen rgba(255, 255, 255, 0.72);\n"
        "@define-color tio_panel_bg #F6F3EC;\n"
        "@define-color tio_panel_border #CBC4B6;\n"
        "@define-color tio_ink #23201C;\n"
        "@define-color tio_ink_muted #686157;\n"
        "@define-color tio_key_top #FBF9F5;\n"
        "@define-color tio_key_bot #EBE6DC;\n"
        "@define-color tio_key_hover_top #FFFFFF;\n"
        "@define-color tio_key_hover_bot #F1ECE3;\n"
        "@define-color tio_key_active #DFD9CD;\n"
        "@define-color tio_key_border #C0B8AA;\n"
        "@define-color tio_key_skirt #B0A798;\n"
        "@define-color tio_key_hi rgba(255, 255, 255, 0.90);\n"
        "@define-color tio_key_shadow rgba(38, 30, 20, 0.12);\n"
        "@define-color tio_well_bg #FCFBF8;\n"
        "@define-color tio_well_border #BDB5A7;\n"
        "@define-color tio_well_shadow rgba(38, 30, 20, 0.14);\n"
        "@define-color tio_tab_bg #DDD7CB;\n"
        "@define-color tio_tab_hover #E9E4DA;\n"
        "@define-color tio_tab_active #F6F3EC;\n"
        "@define-color tio_orange_top #F06936;\n"
        "@define-color tio_orange_bot #DA4F1D;\n"
        "@define-color tio_orange_hover #F57442;\n"
        "@define-color tio_orange_border #AE3A11;\n"
        "@define-color tio_orange_glow rgba(232, 93, 42, 0.34);\n"
        "@define-color tio_green_top #2BA06A;\n"
        "@define-color tio_green_bot #1E7E51;\n"
        "@define-color tio_green_hover #32AF75;\n"
        "@define-color tio_green_border #145B3A;\n"
        "@define-color tio_green_glow rgba(38, 152, 98, 0.45);\n"
        "@define-color tio_amber_top #E8AB2E;\n"
        "@define-color tio_amber_bot #CC8E18;\n"
        "@define-color tio_amber_border #98670C;\n"
        "@define-color tio_amber_ink #231906;\n"
        "@define-color tio_bezel_outer #CBC4B6;\n"
        "@define-color tio_bezel_lip rgba(255, 255, 255, 0.88);\n"
        "@define-color tio_bezel_frame #292724;\n"
        "@define-color tio_screen_bg #15171A;\n"
        "@define-color tio_screen_ink #E7E3DA;\n"
        "@define-color tio_led_off #B4ACA0;\n"
        "@define-color tio_popover_bg #F5F2EB;\n"
        "@define-color tio_popover_border #B8B0A1;\n"
        "@define-color tio_scroll_thumb rgba(76, 68, 56, 0.34);\n"
        "@define-color tio_scroll_thumb_hover rgba(76, 68, 56, 0.56);\n";

    static const char *dark_palette =
        "@define-color tio_chassis_top #26292E;\n"
        "@define-color tio_chassis_bot #1C1E22;\n"
        "@define-color tio_chassis_bg #202226;\n"
        "@define-color tio_deck_top #1B1D21;\n"
        "@define-color tio_deck_bot #141619;\n"
        "@define-color tio_deck_seam #0D0E10;\n"
        "@define-color tio_deck_sheen rgba(255, 255, 255, 0.055);\n"
        "@define-color tio_panel_bg #25282D;\n"
        "@define-color tio_panel_border #363A42;\n"
        "@define-color tio_ink #EAE6DD;\n"
        "@define-color tio_ink_muted #9A958B;\n"
        "@define-color tio_key_top #353941;\n"
        "@define-color tio_key_bot #272B31;\n"
        "@define-color tio_key_hover_top #3D424B;\n"
        "@define-color tio_key_hover_bot #2E323A;\n"
        "@define-color tio_key_active #1F2227;\n"
        "@define-color tio_key_border #464B55;\n"
        "@define-color tio_key_skirt #141619;\n"
        "@define-color tio_key_hi rgba(255, 255, 255, 0.11);\n"
        "@define-color tio_key_shadow rgba(0, 0, 0, 0.42);\n"
        "@define-color tio_well_bg #15171B;\n"
        "@define-color tio_well_border #3B4049;\n"
        "@define-color tio_well_shadow rgba(0, 0, 0, 0.55);\n"
        "@define-color tio_tab_bg #1A1C20;\n"
        "@define-color tio_tab_hover #24272D;\n"
        "@define-color tio_tab_active #2B2F36;\n"
        "@define-color tio_orange_top #F36F39;\n"
        "@define-color tio_orange_bot #D24E1E;\n"
        "@define-color tio_orange_hover #FA7C48;\n"
        "@define-color tio_orange_border #93320F;\n"
        "@define-color tio_orange_glow rgba(243, 111, 57, 0.42);\n"
        "@define-color tio_green_top #2EB074;\n"
        "@define-color tio_green_bot #1F8757;\n"
        "@define-color tio_green_hover #37C181;\n"
        "@define-color tio_green_border #125838;\n"
        "@define-color tio_green_glow rgba(46, 176, 116, 0.55);\n"
        "@define-color tio_amber_top #F0B63A;\n"
        "@define-color tio_amber_bot #D0941B;\n"
        "@define-color tio_amber_border #8B5F0B;\n"
        "@define-color tio_amber_ink #1B1304;\n"
        "@define-color tio_bezel_outer #121417;\n"
        "@define-color tio_bezel_lip rgba(255, 255, 255, 0.08);\n"
        "@define-color tio_bezel_frame #0D0F12;\n"
        "@define-color tio_screen_bg #101215;\n"
        "@define-color tio_screen_ink #EAE6DD;\n"
        "@define-color tio_led_off #555A63;\n"
        "@define-color tio_popover_bg #25282E;\n"
        "@define-color tio_popover_border #414650;\n"
        "@define-color tio_scroll_thumb rgba(234, 230, 221, 0.24);\n"
        "@define-color tio_scroll_thumb_hover rgba(234, 230, 221, 0.44);\n";

    gtk_css_provider_load_from_string(*slot, dark ? dark_palette : light_palette);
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

static inline void tio_retro_sync_palette(const char *theme_pref)
{
    gboolean dark = FALSE;
    if (!g_strcmp0(theme_pref, "dark")) dark = TRUE;
    else if (!g_strcmp0(theme_pref, "light")) dark = FALSE;
    else dark = tio_retro_detect_system_dark();
    tio_retro_apply_palette(dark);
}

static inline void tio_retro_settings_theme_notify(GObject *obj, GParamSpec *pspec, gpointer data)
{
    (void)obj; (void)pspec; (void)data;
    tio_retro_apply_palette(tio_retro_detect_system_dark());
}
static inline void tio_retro_install_css(void)
{
    GdkDisplay *display = gdk_display_get_default();
    if (!display) return;
    GtkSettings *settings = gtk_settings_get_default();
    if (settings && !g_object_get_data(G_OBJECT(settings), "tio-retro-bound")) {
        g_object_set_data(G_OBJECT(settings), "tio-retro-bound", GINT_TO_POINTER(1));
        g_signal_connect(settings, "notify::gtk-application-prefer-dark-theme",
                         G_CALLBACK(tio_retro_settings_theme_notify), NULL);
    }
    tio_retro_apply_palette(tio_retro_detect_system_dark());
    static const char *const css_chunks[] = {
        /* 1. Chassis, Unified Chrome & Tactile Tabs */
        "window, window.background {"
        "  background-color: @tio_chassis_bg;"
        "  background-image: linear-gradient(to bottom, @tio_chassis_top, @tio_chassis_bot);"
        "  color: @tio_ink;"
        "}"
        "window.tio-workspace.csd { border-radius: 12px; border: 1px solid @tio_deck_seam; }"
        "window.tio-workspace.csd .workspace-content { border-radius: 12px; background-color: transparent; }"
        "window.tio-workspace.maximized, window.tio-workspace.fullscreen,"
        "window.tio-workspace.maximized .workspace-content, window.tio-workspace.fullscreen .workspace-content {"
        "  border-radius: 0; border: none;"
        "}"
        ".tio-hidden-titlebar { min-height: 0; min-width: 0; padding: 0; margin: 0; border: none; background: none; box-shadow: none; }"
        "window.tio-unified notebook > header.top {"
        "  min-height: 36px; padding: 0 8px 0 6px;"
        "  background-image: linear-gradient(to bottom, @tio_deck_top, @tio_deck_bot);"
        "  border-bottom: 1px solid @tio_deck_seam; box-shadow: inset 0 1px 0 @tio_deck_sheen;"
        "}"
        "window.tio-unified notebook > header.top > tabs { margin: 0 0 0 4px; }"
        "window.tio-unified notebook > header.top > tabs > tab {"
        "  min-height: 26px; margin: 5px 2px 4px 2px; padding: 0 6px 0 10px;"
        "  border-radius: 6px; border: 1px solid transparent;"
        "  background-color: @tio_tab_bg; background-image: none; color: @tio_ink_muted;"
        "  box-shadow: inset 0 1px 2px @tio_well_shadow;"
        "  transition: background-color 110ms ease, color 110ms ease;"
        "}"
        "window.tio-unified notebook > header.top > tabs > tab:hover { background-color: @tio_tab_hover; color: @tio_ink; }"
        "window.tio-unified notebook > header.top > tabs > tab:checked {"
        "  background-color: @tio_tab_active;"
        "  background-image: linear-gradient(to bottom, @tio_key_top, @tio_tab_active);"
        "  color: @tio_ink; font-weight: 600; border: 1px solid @tio_key_border;"
        "  box-shadow: inset 0 2px 0 @tio_orange_top, 0 1px 2px @tio_key_shadow;"
        "}"
        "window.tio-unified notebook > header.top > tabs > tab button {"
        "  min-width: 18px; min-height: 18px; padding: 0; border-radius: 4px;"
        "  background: none; border: none; box-shadow: none; color: @tio_ink_muted;"
        "}"
        "window.tio-unified notebook > header.top > tabs > tab button:hover { background-color: alpha(@tio_ink, 0.10); color: @tio_ink; }"
        "window.tio-unified notebook > stack { background-color: transparent; }",

        /* 2. Tactile Mechanical Keycaps, Action Buttons & Macro Keys */
        "window .compact-controls { font-size: 0.95em; }"
        "window button, window .compact-controls dropdown > button,"
        "window .compact-controls menubutton > button, window .compact-controls togglebutton {"
        "  min-height: 26px; padding: 2px 10px; border-radius: 6px; color: @tio_ink; font-weight: 500;"
        "  background-image: linear-gradient(to bottom, @tio_key_top, @tio_key_bot);"
        "  border: 1px solid @tio_key_border; border-bottom-color: @tio_key_skirt;"
        "  box-shadow: inset 0 1px 0 @tio_key_hi, 0 1px 2px @tio_key_shadow;"
        "  transition: background-image 100ms ease, border-color 100ms ease, box-shadow 100ms ease;"
        "}"
        "window button:hover:not(:disabled), window .compact-controls dropdown > button:hover:not(:disabled),"
        "window .compact-controls menubutton > button:hover:not(:disabled), window .compact-controls togglebutton:hover:not(:disabled) {"
        "  background-image: linear-gradient(to bottom, @tio_key_hover_top, @tio_key_hover_bot);"
        "}"
        "window button:active:not(:disabled), window .compact-controls dropdown > button:active:not(:disabled),"
        "window .compact-controls togglebutton:active:not(:disabled) {"
        "  background-color: @tio_key_active; background-image: none; box-shadow: inset 0 1px 3px @tio_well_shadow;"
        "}"
        "window button.flat, window button.image-button {"
        "  background: none; border-color: transparent; box-shadow: none;"
        "}"
        "window button.flat:hover:not(:disabled), window button.image-button:hover:not(:disabled) {"
        "  background-color: alpha(@tio_ink, 0.08); border-color: transparent;"
        "}"
        "window.tio-unified notebook > header.top button,"
        "window.tio-unified notebook > header.top menubutton > button {"
        "  min-height: 24px; min-width: 24px; padding: 0 8px; margin: 4px 1px;"
        "  border-radius: 6px; border: 1px solid transparent; background: none; box-shadow: none;"
        "  color: @tio_ink; font-weight: 600; font-size: 0.92em;"
        "}"
        "window.tio-unified notebook > header.top button:hover,"
        "window.tio-unified notebook > header.top menubutton > button:hover {"
        "  background-image: linear-gradient(to bottom, @tio_key_top, @tio_key_bot);"
        "  border-color: @tio_key_border; box-shadow: inset 0 1px 0 @tio_key_hi, 0 1px 1px @tio_key_shadow;"
        "}"
        "window.tio-unified notebook > header.top menubutton > button:checked {"
        "  background-color: @tio_key_active; background-image: none; border-color: @tio_key_border;"
        "  box-shadow: inset 0 1px 3px @tio_well_shadow;"
        "}"
        "window.tio-unified notebook > header.top > tabs > tab button {"
        "  min-width: 18px; min-height: 18px; padding: 0; margin: 0; border-radius: 4px;"
        "  background: none; border: none; box-shadow: none; color: @tio_ink_muted;"
        "}"
        "window .compact-controls button:disabled, window .compact-controls dropdown > button:disabled,"
        "window .compact-controls entry:disabled { opacity: 0.54; }",

        /* 2b. Action Buttons (Signal Emerald Connect / Braun Orange Disconnect & Send) & Macro Keys */
        "window button.connect-button, window .compact-controls button.connect-button,"
        "window button.suggested-action, window .compact-controls button.suggested-action {"
        "  min-width: 98px; color: #FFFDF8; font-weight: 700; text-shadow: 0 -1px 0 rgba(0, 0, 0, 0.24);"
        "  background-image: linear-gradient(to bottom, @tio_green_top, @tio_green_bot);"
        "  border: 1px solid @tio_green_border; border-bottom-color: @tio_green_border;"
        "  box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.28), 0 1px 3px @tio_key_shadow;"
        "}"
        "window button.connect-button:hover:not(:disabled), window .compact-controls button.connect-button:hover:not(:disabled),"
        "window button.suggested-action:hover:not(:disabled) {"
        "  background-image: linear-gradient(to bottom, @tio_green_hover, @tio_green_bot);"
        "}"
        "window button.connect-button.is-connected, window .compact-controls button.connect-button.is-connected,"
        "window button.destructive-action, window .compact-controls button.destructive-action {"
        "  color: #FFFDF8; font-weight: 700; text-shadow: 0 -1px 0 rgba(0, 0, 0, 0.24);"
        "  background-image: linear-gradient(to bottom, @tio_orange_top, @tio_orange_bot);"
        "  border: 1px solid @tio_orange_border; border-bottom-color: @tio_orange_border;"
        "  box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.28), 0 1px 3px @tio_key_shadow;"
        "}"
        "window button.connect-button.is-connected:hover:not(:disabled), window .compact-controls button.connect-button.is-connected:hover:not(:disabled),"
        "window button.destructive-action:hover:not(:disabled) {"
        "  background-image: linear-gradient(to bottom, @tio_orange_hover, @tio_orange_bot);"
        "}"
        "window button.tio-send-button, window .compact-controls button.tio-send-button {"
        "  min-width: 72px; color: #FFFDF8; font-weight: 700; text-shadow: 0 -1px 0 rgba(0, 0, 0, 0.22);"
        "  background-image: linear-gradient(to bottom, @tio_orange_top, @tio_orange_bot);"
        "  border: 1px solid @tio_orange_border; border-bottom-color: @tio_orange_border;"
        "  box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.26), 0 1px 2px @tio_key_shadow;"
        "}"
        "window button.tio-send-button:hover:not(:disabled), window .compact-controls button.tio-send-button:hover:not(:disabled) {"
        "  background-image: linear-gradient(to bottom, @tio_orange_hover, @tio_orange_bot);"
        "}"
        "window button.tio-macro-key, window .compact-controls button.tio-macro-key {"
        "  font-family: monospace; font-size: 0.90em; font-weight: 600; padding: 2px 11px;"
        "  box-shadow: inset 0 1px 0 @tio_key_hi, 0 2px 0 @tio_key_skirt, 0 2px 3px @tio_key_shadow;"
        "}"
        "window button.tio-macro-key:active:not(:disabled) { box-shadow: inset 0 1px 3px @tio_well_shadow; }"
        "window togglebutton.tio-hex-latch:checked, window .compact-controls togglebutton:checked {"
        "  color: @tio_amber_ink; font-weight: 700;"
        "  background-image: linear-gradient(to bottom, @tio_amber_top, @tio_amber_bot);"
        "  border: 1px solid @tio_amber_border;"
        "  box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.38), 0 0 6px @tio_orange_glow;"
        "}",

        /* 3. Recessed Wells, LEDs, Console Bezel, Cards, Popovers & Scrollbars */
        "window entry, window searchentry, window spinbutton {"
        "  min-height: 26px; padding: 2px 8px; border-radius: 6px; outline: none;"
        "  background-color: @tio_well_bg; background-image: none; color: @tio_ink;"
        "  border: 1px solid @tio_well_border; box-shadow: inset 0 1px 3px @tio_well_shadow;"
        "}"
        "window entry:focus-within, window searchentry:focus-within, window spinbutton:focus-within {"
        "  outline: none; border-color: @tio_orange_top;"
        "  box-shadow: inset 0 1px 2px @tio_well_shadow, 0 0 0 2px @tio_orange_glow;"
        "}"
        "window textview:not(.highlight-view), window textview:not(.highlight-view) text {"
        "  background-color: @tio_well_bg; color: @tio_ink;"
        "}"
        "window scrolledwindow { border-radius: 7px; }"
        "window spinbutton > button {"
        "  min-height: 20px; padding: 0 6px; border: none; box-shadow: none; background: none;"
        "}"
        "window checkbutton > check {"
        "  border-radius: 4px; background-color: @tio_well_bg;"
        "  border: 1px solid @tio_well_border; box-shadow: inset 0 1px 2px @tio_well_shadow;"
        "}"
        "window checkbutton > check:checked {"
        "  background-image: linear-gradient(to bottom, @tio_orange_top, @tio_orange_bot);"
        "  border-color: @tio_orange_border; color: #FFFDF8; box-shadow: inset 0 1px 0 rgba(255, 255, 255, 0.25);"
        "}"
        "window .tio-status-led {"
        "  min-width: 8px; min-height: 8px; border-radius: 99px; margin-top: 2px; margin-bottom: 2px;"
        "  background-color: @tio_led_off; border: 1px solid rgba(0, 0, 0, 0.28);"
        "  box-shadow: inset 0 1px 1px rgba(0, 0, 0, 0.35);"
        "}"
        "window .tio-status-led.is-live {"
        "  background-image: radial-gradient(circle at 35% 30%, #7CF5B8, @tio_green_top 58%, @tio_green_bot);"
        "  border-color: @tio_green_border;"
        "  box-shadow: 0 0 7px @tio_green_glow, inset 0 1px 1px rgba(255, 255, 255, 0.45);"
        "}"
        ".terminal-frame {"
        "  border: 2px solid @tio_bezel_frame; border-radius: 9px; padding: 2px;"
        "  background-color: @tio_screen_bg;"
        "  box-shadow: 0 1px 0 @tio_bezel_lip, inset 0 2px 6px rgba(0, 0, 0, 0.65);"
        "}"
#ifdef G_OS_WIN32
        "textview.highlight-view, textview.highlight-view text { font-family: monospace, \"Noto Sans SC\"; }"
#endif
        "textview.highlight-view, textview.highlight-view text { background-color: @tio_screen_bg; color: @tio_screen_ink; }"
        "window .dim-label { color: @tio_ink_muted; opacity: 1.0; }"
        ".session-status { font-size: 0.88em; font-variant-numeric: tabular-nums; font-family: monospace; color: @tio_ink_muted; }"
        ".tabular-nums { font-variant-numeric: tabular-nums; }"
        ".tio-panel-strip {"
        "  background-color: @tio_panel_bg; border: 1px solid @tio_panel_border; border-radius: 8px;"
        "  padding: 5px 8px; box-shadow: inset 0 1px 0 @tio_key_hi, 0 1px 2px @tio_key_shadow;"
        "}"
        "popover > contents {"
        "  background-color: @tio_popover_bg; color: @tio_ink; border: 1px solid @tio_popover_border;"
        "  border-radius: 10px; box-shadow: 0 8px 24px rgba(0, 0, 0, 0.26), inset 0 1px 0 @tio_key_hi;"
        "}"
        "popover .menu-item { padding: 4px 12px; min-height: 26px; border-radius: 6px; font-weight: 500; }"
        ".settings-title { font-size: 1.12em; font-weight: 700; color: @tio_ink; }"
        ".settings-section-title { font-size: 0.75em; font-weight: 700; letter-spacing: 0.08em; color: @tio_ink_muted; margin-top: 6px; }"
        ".settings-card {"
        "  background-color: @tio_panel_bg; border: 1px solid @tio_panel_border; border-radius: 9px;"
        "  padding: 10px 12px; box-shadow: inset 0 1px 0 @tio_key_hi, 0 1px 2px @tio_key_shadow;"
        "}"
        ".settings-hint { font-size: 0.82em; color: @tio_ink_muted; }"
        ".settings-version { font-weight: 700; font-family: monospace; color: @tio_orange_top; }"
        ".session-settings { padding: 4px 0 6px 0; }"
        ".settings-switcher button { min-width: 0; padding: 2px 12px; }"
        "stackswitcher.settings-switcher > button:checked, stackswitcher.settings-switcher > button:checked:hover {"
        "  background-image: linear-gradient(to bottom, @tio_orange_top, @tio_orange_bot); color: #FFFDF8; border-color: @tio_orange_border;"
        "}"
        ".scroll-bottom { margin: 12px; border-radius: 99px; padding: 4px 14px; font-weight: 700; opacity: 0.96; }"
        "scrollbar slider { background-color: @tio_scroll_thumb; border-radius: 99px; }"
        "scrollbar slider:hover { background-color: @tio_scroll_thumb_hover; }",
        NULL
    };
    g_autofree gchar *joined = g_strjoinv("\n", (gchar **)css_chunks);
    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(provider, joined);
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    g_object_unref(provider);
}
