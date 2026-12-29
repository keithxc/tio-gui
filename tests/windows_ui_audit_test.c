/* SPDX-License-Identifier: GPL-3.0-only */
/* Live Windows frontend UI geometry + text audit harness.
 * Exercises the real Windows production UI (serial_windows_main.c) across
 * main workspace states, popovers, overflow menus, and dialogs, saving 2x PNG
 * captures plus text-clip and geometry-defect JSON reports. */
#define main windows_console_real_main
#include "../src/serial_windows_main.c"
#undef main

#include "ui_text_audit.h"
#include "ui_geometry_audit.h"
#include "serial_plotter.h"
#include "workspace_profile.h"
#include "workspace_profile_ui.h"
#include "win_wave.h"
#ifdef G_OS_WIN32
#include <gdk/win32/gdkwin32.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    App *app;
    const char *out_dir;
    guint text_defects;
    guint geo_defects;
    guint states;
} AuditCtx;

static void pump(int ms)
{
    gint64 deadline = g_get_monotonic_time() + (gint64)ms * 1000;
    while (g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
}

static void on_after_paint(GdkFrameClock *clock, gpointer data)
{
    (void)clock;
    ++*(guint *)data;
}

static void settle_widget(GtkWidget *w)
{
    if (!w) return;
    gint64 map_deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (!gtk_widget_get_mapped(w) && g_get_monotonic_time() < map_deadline) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    if (!gtk_widget_get_mapped(w)) {
        g_printerr("AUDIT_WARN widget %s never mapped\n", G_OBJECT_TYPE_NAME(w));
        return;
    }
    GdkFrameClock *clock = gtk_widget_get_frame_clock(w);
    if (!clock) { pump(150); return; }
    guint frames = 0;
    gulong id = g_signal_connect_after(clock, "after-paint", G_CALLBACK(on_after_paint), &frames);
    gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    gtk_widget_queue_draw(w);
    while (frames < 3 && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        if (frames < 3) gtk_widget_queue_draw(w);
        g_usleep(1000);
    }
    g_signal_handler_disconnect(clock, id);
    pump(60);
}

static void audit_state(AuditCtx *ctx, GtkWidget *target, const char *name)
{
    if (!target) {
        g_printerr("AUDIT_SKIP %s (null target)\n", name);
        return;
    }
    settle_widget(target);
    if (!gtk_widget_get_mapped(target)) {
        g_printerr("AUDIT_SKIP %s (not mapped)\n", name);
        return;
    }
    ctx->states++;
    guint td = tio_ui_audit_capture(target, ctx->out_dir, name);
    guint gd = tio_ui_geometry_audit(target, GTK_IS_POPOVER(target) ? ctx->app->window : NULL,
                                     ctx->out_dir, name);
    ctx->text_defects += td;
    ctx->geo_defects += gd;
}

static GtkWidget *find_by_css_class(GtkWidget *root, const char *cls)
{
    if (!root) return NULL;
    if (gtk_widget_has_css_class(root, cls)) return root;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = find_by_css_class(c, cls);
        if (found) return found;
    }
    return NULL;
}

static GtkWidget *find_by_type(GtkWidget *root, GType type)
{
    if (!root) return NULL;
    if (G_TYPE_CHECK_INSTANCE_TYPE(root, type)) return root;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = find_by_type(c, type);
        if (found) return found;
    }
    return NULL;
}

static GtkWidget *find_button_by_i18n(GtkWidget *root, const char *key, const char *id)
{
    if (!root) return NULL;
    const char *val = g_object_get_data(G_OBJECT(root), key);
    if (val && !g_strcmp0(val, id)) return root;
    if (GTK_IS_MENU_BUTTON(root)) {
        GtkPopover *pop = gtk_menu_button_get_popover(GTK_MENU_BUTTON(root));
        if (pop) {
            GtkWidget *in_pop = find_button_by_i18n(GTK_WIDGET(pop), key, id);
            if (in_pop) return in_pop;
        }
    }
    if (GTK_IS_EXPANDER(root)) {
        GtkWidget *exp_child = gtk_expander_get_child(GTK_EXPANDER(root));
        if (exp_child) {
            GtkWidget *in_exp = find_button_by_i18n(exp_child, key, id);
            if (in_exp) return in_exp;
        }
    }
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = find_button_by_i18n(c, key, id);
        if (found) return found;
    }
    return NULL;
}

static GtkWidget *find_menu_button_by_label_or_icon(GtkWidget *root, const char *label, const char *icon)
{
    if (!root) return NULL;
    if (GTK_IS_MENU_BUTTON(root)) {
        if (label && !g_strcmp0(gtk_menu_button_get_label(GTK_MENU_BUTTON(root)), label)) return root;
        if (icon && !g_strcmp0(gtk_menu_button_get_icon_name(GTK_MENU_BUTTON(root)), icon)) return root;
    }
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = find_menu_button_by_label_or_icon(c, label, icon);
        if (found) return found;
    }
    return NULL;
}

static GtkWindow *find_transient_window(GtkWindow *parent, GtkWindow *ignore)
{
    GListModel *toplevels = gtk_window_get_toplevels();
    for (guint i = g_list_model_get_n_items(toplevels); i > 0; --i) {
        g_autoptr(GtkWindow) w = g_list_model_get_item(toplevels, i - 1);
        if (w != parent && w != ignore && gtk_window_get_transient_for(w) == parent &&
            gtk_widget_get_visible(GTK_WIDGET(w)))
            return w;
    }
    return NULL;
}

static void resize_main(GtkWindow *win, int w, int h)
{
    gtk_window_set_default_size(win, w, h);
#ifdef G_OS_WIN32
    GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(win));
    if (surf && GDK_IS_WIN32_SURFACE(surf)) {
        HWND hwnd = gdk_win32_surface_get_handle(surf);
        if (hwnd) {
            double scale = gdk_surface_get_scale(surf);
            RECT cr = {0}, wr = {0};
            GetClientRect(hwnd, &cr);
            GetWindowRect(hwnd, &wr);
            int dx = (wr.right - wr.left) - (cr.right - cr.left);
            int dy = (wr.bottom - wr.top) - (cr.bottom - cr.top);
            SetWindowPos(hwnd, NULL, 0, 0,
                         (int)(w * scale + 0.5) + dx, (int)(h * scale + 0.5) + dy,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
#endif
    gtk_widget_queue_resize(GTK_WIDGET(win));
    pump(250);
    settle_widget(GTK_WIDGET(win));
}

static void audit_popover(AuditCtx *ctx, GtkMenuButton *btn, const char *state)
{
    if (!btn || !gtk_widget_get_mapped(GTK_WIDGET(btn))) {
        g_printerr("AUDIT_SKIP %s (menu button not mapped)\n", state);
        return;
    }
    gtk_menu_button_popup(btn);
    pump(120);
    GtkWidget *pop = GTK_WIDGET(gtk_menu_button_get_popover(btn));
    audit_state(ctx, pop, state);
    gtk_menu_button_popdown(btn);
    pump(80);
    settle_widget(GTK_WIDGET(ctx->app->window));
}

static void run_audit_suite(AuditCtx *ctx)
{
    App *app = ctx->app;
    Tab *tab = g_ptr_array_index(app->tabs, 0);
    settle_widget(GTK_WIDGET(app->window));

    /* Log display / font / scale diagnostics */
    g_autofree char *font_name = NULL;
    g_object_get(gtk_settings_get_default(), "gtk-font-name", &font_name, NULL);
    GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(app->window));
    double scale = surf ? gdk_surface_get_scale(surf) : 1.0;
    GskRenderer *renderer = gtk_native_get_renderer(GTK_NATIVE(app->window));
    g_print("WIN_ENV font=\"%s\" scale=%.2f win=%dx%d renderer=%s\n",
            font_name ? font_name : "", scale,
            gtk_widget_get_width(GTK_WIDGET(app->window)),
            gtk_widget_get_height(GTK_WIDGET(app->window)),
            renderer ? G_OBJECT_TYPE_NAME(renderer) : "none");

    /* 01: Fresh initial zh_CN light state */
    gtk_drop_down_set_selected(app->theme, 1); /* Light */
    pump(150);
    audit_state(ctx, GTK_WIDGET(app->window), "01-main-zh-light-1000x720");

    /* Seed realistic serial text, ports, history & a second tab */
    GtkStringList *ports = gtk_string_list_new((const char *const[]){"COM3", "COM12", NULL});
    tab->refreshing = TRUE;
    tio_ui_sync_string_dropdown(tab->ports, ports, 0);
    tab->refreshing = FALSE;
    g_object_unref(ports);
    text(tab->device, "COM3");
    gtk_label_set_text(tab->title, "COM3");
    const char *sample_log =
        "[boot] STM32H743 rev V @ 480MHz\n"
        "[uart] USART1 115200 8N1 ready\n"
        "[warn] voltage rail 3.21V slightly low\n"
        "[err]  SPI flash timeout on sector 0x04\n"
        "[ok]   retry succeeded, sensors online\n"
        "temp=24.6C  vbus=5.02V  heap=19420B\n";
    tio_highlighter_feed(tab->highlighter, (const guint8 *)sample_log, strlen(sample_log));
    tio_highlighter_flush(tab->highlighter);
    tio_settings_push_history(&app->settings, "AT+GMR");
    tio_settings_push_history(&app->settings, "sensor --dump --verbose");
    tio_settings_push_history(&app->settings, "reboot bootloader");
    tio_ui_set_connected_visual(tab->connect, tab->status_led, TRUE);
    tio_ui_connection_label(tab->connect, TRUE);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->send), TRUE);
    gtk_widget_set_sensitive(GTK_WIDGET(tab->send_button), TRUE);
    windows_console_new_tab(app, &app->settings.defaults);
    gtk_notebook_set_current_page(app->notebook, 0);
    pump(150);

    /* 02: Populated zh_CN Light & Dark */
    audit_state(ctx, GTK_WIDGET(app->window), "02-main-populated-zh-light");
    gtk_drop_down_set_selected(app->theme, 2); /* Dark */
    pump(150);
    audit_state(ctx, GTK_WIDGET(app->window), "03-main-populated-zh-dark");

    /* 04-05: English Light & Dark */
    gtk_drop_down_set_selected(app->language, native_language_index("en")); /* English */
    pump(150);
    audit_state(ctx, GTK_WIDGET(app->window), "04-main-en-dark");
    gtk_drop_down_set_selected(app->theme, 1); /* Light */
    pump(150);
    audit_state(ctx, GTK_WIDGET(app->window), "05-main-en-light");

    /* Switch back to zh_CN Light for all popovers & dialogs */
    gtk_drop_down_set_selected(app->language, native_language_index("zh_CN"));
    pump(150);

    /* 06-07: Tools popover (collapsed & expanded) */
    GtkWidget *chrome = gtk_notebook_get_action_widget(app->notebook, GTK_PACK_START);
    GtkWidget *tools_btn = find_by_type(chrome, GTK_TYPE_MENU_BUTTON);
    if (tools_btn) {
        audit_popover(ctx, GTK_MENU_BUTTON(tools_btn), "06-popover-tools-zh-light");
        GtkPopover *tpop = gtk_menu_button_get_popover(GTK_MENU_BUTTON(tools_btn));
        GtkWidget *exp = tpop ? find_by_type(GTK_WIDGET(tpop), GTK_TYPE_EXPANDER) : NULL;
        if (exp) gtk_expander_set_expanded(GTK_EXPANDER(exp), TRUE);
        audit_popover(ctx, GTK_MENU_BUTTON(tools_btn), "07-popover-tools-expanded-zh-light");
        if (exp) gtk_expander_set_expanded(GTK_EXPANDER(exp), FALSE);
    }

    /* 08: Lines / Options popover */
    audit_popover(ctx, GTK_MENU_BUTTON(tab->workspace.lines), "08-popover-lines-options-zh-light");

    /* 09: Advanced (Connection and logging) expanded + Serial lines expanded */
    GtkWidget *conn_exp = find_by_type(tab->workspace.options, GTK_TYPE_EXPANDER);
    if (conn_exp) {
        gtk_expander_set_expanded(GTK_EXPANDER(conn_exp), TRUE);
        GtkWidget *line_exp = find_by_type(tab->advanced, GTK_TYPE_EXPANDER);
        if (line_exp) gtk_expander_set_expanded(GTK_EXPANDER(line_exp), TRUE);
        pump(150);
        audit_state(ctx, GTK_WIDGET(app->window), "09-advanced-expanded-zh-light");
        /* 10: Profiles popover */
        GtkWidget *prof_btn = find_by_type(tab->advanced, GTK_TYPE_MENU_BUTTON);
        if (prof_btn) audit_popover(ctx, GTK_MENU_BUTTON(prof_btn), "10-popover-profiles-zh-light");
        gtk_expander_set_expanded(GTK_EXPANDER(conn_exp), FALSE);
        pump(100);
    }

    /* 11-13: Timed, HEX, and History popovers */
    GtkWidget *timed_btn = find_by_css_class(tab->workspace.send, "tio-timed");
    GtkWidget *hex_btn = find_by_css_class(tab->workspace.send, "tio-hex-options");
    GtkWidget *hist_btn = find_menu_button_by_label_or_icon(tab->workspace.send, NULL, "document-open-recent-symbolic");
    if (timed_btn) audit_popover(ctx, GTK_MENU_BUTTON(timed_btn), "11-popover-timed-zh-light");
    if (hex_btn) audit_popover(ctx, GTK_MENU_BUTTON(hex_btn), "12-popover-hex-zh-light");
    if (hist_btn) audit_popover(ctx, GTK_MENU_BUTTON(hist_btn), "13-popover-history-zh-light");

    /* 14: Search bar open */
    gtk_search_bar_set_search_mode(tab->search_bar, TRUE);
    gtk_editable_set_text(GTK_EDITABLE(tab->search), "USART1");
    pump(120);
    audit_state(ctx, GTK_WIDGET(app->window), "14-search-bar-zh-light");
    gtk_search_bar_set_search_mode(tab->search_bar, FALSE);
    pump(80);

    /* 15-18: Quick Commands deck (bottom light, bottom dark, editor popover, manage popover, right dock) */
    GtkWidget *cmd_toggle = g_object_get_data(G_OBJECT(tab->workspace.quick), "tio-commands-toggle");
    if (cmd_toggle) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(cmd_toggle), TRUE);
        pump(150);
        audit_state(ctx, GTK_WIDGET(app->window), "15-quick-deck-bottom-zh-light");
        gtk_drop_down_set_selected(app->theme, 2);
        pump(150);
        audit_state(ctx, GTK_WIDGET(app->window), "16-quick-deck-bottom-zh-dark");
        gtk_drop_down_set_selected(app->theme, 1);
        pump(150);

        GtkWidget *deck = g_object_get_data(G_OBJECT(tab->page), "tio-command-deck");
        GtkWidget *add_cmd = find_menu_button_by_label_or_icon(deck, "+", NULL);
        GtkWidget *grp_menu = find_menu_button_by_label_or_icon(deck, NULL, "open-menu-symbolic");
        if (add_cmd) audit_popover(ctx, GTK_MENU_BUTTON(add_cmd), "17-popover-cmd-editor-zh-light");
        if (grp_menu) {
            audit_popover(ctx, GTK_MENU_BUTTON(grp_menu), "18-popover-cmd-groups-zh-light");
            GtkWidget *dock_btn = find_button_by_i18n(GTK_WIDGET(gtk_menu_button_get_popover(GTK_MENU_BUTTON(grp_menu))),
                                                      "i18n-label", "Bottom / right dock");
            if (dock_btn) {
                g_signal_emit_by_name(dock_btn, "clicked");
                pump(150);
                audit_state(ctx, GTK_WIDGET(app->window), "19-quick-deck-right-zh-light");
                g_signal_emit_by_name(dock_btn, "clicked");
                pump(100);
            }
        }
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(cmd_toggle), FALSE);
        pump(100);
    }

    /* 20: Narrow width 620x720 + overflow popover */
    resize_main(app->window, 620, 720);
    audit_state(ctx, GTK_WIDGET(app->window), "20-main-narrow-620-zh-light");
    GtkWidget *ov = find_by_css_class(tab->workspace.toolbar, "tio-overflow");
    if (ov && gtk_widget_get_child_visible(ov))
        audit_popover(ctx, GTK_MENU_BUTTON(ov), "21-popover-overflow-620-zh-light");
    else
        g_printerr("AUDIT_NOTE 21-popover-overflow not triggered at width=%d\n",
                   gtk_widget_get_width(GTK_WIDGET(app->window)));
    resize_main(app->window, 1000, 720);

    /* 22: Send sequences dialog */
    win_wave_sequences(NULL, tab);
    pump(200);
    if (tab->sequence_window) {
        audit_state(ctx, tab->sequence_window, "22-dialog-sequences-zh-light");
        gtk_window_destroy(GTK_WINDOW(tab->sequence_window));
        pump(100);
    }

    /* 23: Highlight rules dialog (with presets populated) */
    GtkWidget *hl_btn = find_button_by_i18n(chrome, "i18n-label", "Highlight rules…");
    if (!hl_btn) {
        g_printerr("AUDIT_SKIP 23-dialog-highlight-zh-light (hl_btn not found)\n");
    } else {
        g_signal_emit_by_name(hl_btn, "clicked");
        pump(200);
        GtkWindow *hl_win = find_transient_window(app->window, NULL);
        if (!hl_win) {
            g_printerr("AUDIT_SKIP 23-dialog-highlight-zh-light (hl_win not found)\n");
        } else {
            /* Click presets button (2nd button in wrap bar) if rows are empty */
            GtkWidget *editor_root = find_by_type(GTK_WIDGET(hl_win), GTK_TYPE_SCROLLED_WINDOW);
            if (editor_root) {
                GtkWidget *vp = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(editor_root));
                GtkWidget *er = GTK_IS_VIEWPORT(vp) ? gtk_viewport_get_child(GTK_VIEWPORT(vp)) : vp;
                GtkWidget *bar = er ? gtk_widget_get_next_sibling(gtk_widget_get_first_child(er)) : NULL;
                GtkWidget *b1 = bar ? gtk_widget_get_first_child(bar) : NULL;
                GtkWidget *b2 = b1 ? gtk_widget_get_next_sibling(b1) : NULL;
                if (b2 && GTK_IS_BUTTON(b2)) g_signal_emit_by_name(b2, "clicked");
            }
            pump(200);
            audit_state(ctx, GTK_WIDGET(hl_win), "23-dialog-highlight-zh-light");
            gtk_window_destroy(hl_win);
            pump(100);
        }
    }

    /* 24: Telemetry Plotter dialog */
    GtkWindow *plotter = tio_plotter_open(tab->page, app->window);
    if (plotter) {
        const char *waves = "temp:23.4,volt:3.31\ntemp:24.0,volt:3.29\ntemp:24.8,volt:3.30\ntemp:25.2,volt:3.28\n";
        tio_plotter_feed(tab->page, (const guint8 *)waves, strlen(waves));
        pump(200);
        audit_state(ctx, GTK_WIDGET(plotter), "24-dialog-plotter-zh-light");
        gtk_window_destroy(plotter);
        pump(100);
    }

    /* 25: XMODEM transfer dialog */
    win_bench_transfer_open(tab);
    pump(200);
    GtkWindow *xmodem = find_transient_window(app->window, NULL);
    if (xmodem) {
        audit_state(ctx, GTK_WIDGET(xmodem), "25-dialog-xmodem-zh-light");
        gtk_window_close(xmodem);
        pump(100);
    }

    /* 26: Software updates dialog */
    tio_release_ui_show(app->window);
    pump(200);
    GtkWidget *upd = tio_release_ui_widget(app->window, "dialog");
    if (upd) {
        audit_state(ctx, upd, "26-dialog-updates-zh-light");
        gtk_window_close(GTK_WINDOW(upd));
        pump(100);
    }

    /* 27: Portable workspace import preview dialog */
    g_autofree gchar *exported = tio_workspace_profile_encode(&app->settings, NULL);
    if (exported) {
        GtkWindow *preview = tio_workspace_profile_preview(app->window, &app->settings,
            exported, strlen(exported), NULL, NULL, NULL);
        if (preview) {
            pump(200);
            audit_state(ctx, GTK_WIDGET(preview), "27-dialog-workspace-preview-zh-light");
            gtk_window_destroy(preview);
            pump(100);
        }
    }

    /* Reset fake connected flag so quit() won't prompt */
    tab->connected = FALSE;
    g_print("WIN_AUDIT_SUMMARY states=%u text_defects=%u geo_defects=%u\n",
            ctx->states, ctx->text_defects, ctx->geo_defects);
}

static gboolean start_audit_idle(gpointer data)
{
    AuditCtx *ctx = data;
    run_audit_suite(ctx);
    quit(ctx->app);
    return G_SOURCE_REMOVE;
}

static void audit_activate(GtkApplication *application, gpointer data)
{
    AuditCtx *ctx = data;
    activate(application, ctx->app);
    g_timeout_add(300, start_audit_idle, ctx);
}

int main(int argc, char **argv)
{
    const char *out_dir = argc > 1 ? argv[1] : g_getenv("TIO_WIN_AUDIT_DIR");
    if (!out_dir || !*out_dir) out_dir = "win-ui-audit";
    g_setenv("TIO_GUI_DISABLE_UPDATE_CHECK", "1", TRUE);
    g_setenv("TIO_MATRIX_ISOLATED_CONFIG", "1", TRUE);
    windows_console_bundled_runtime();

    App app = {0};
    app.tabs = g_ptr_array_new();
    tio_settings_init(&app.settings);
    replace(&app.settings.language, "zh_CN");
    g_autofree gchar *tmp_dir = g_dir_make_tmp("tio-win-audit-XXXXXX", NULL);
    app.settings_path = g_build_filename(tmp_dir, "serial.ini", NULL);
    windows_console_native_language(app.settings.language);

    AuditCtx ctx = {.app = &app, .out_dir = out_dir};
#ifdef G_OS_WIN32
    app.application = gtk_application_new(NULL, G_APPLICATION_NON_UNIQUE);
#else
    app.application = gtk_application_new("io.github.keithxc.tio_gui.audit", G_APPLICATION_NON_UNIQUE);
#endif
    g_signal_connect(app.application, "activate", G_CALLBACK(audit_activate), &ctx);
    char *empty_argv[] = {argv[0], NULL};
    int result = g_application_run(G_APPLICATION(app.application), 1, empty_argv);
    g_object_unref(app.application);
    tio_settings_clear(&app.settings);
    g_ptr_array_unref(app.tabs);
    g_free(app.settings_path);
    g_free(windows_console_native_font_path);
    g_print("WIN_AUDIT_EXIT code=%d text_defects=%u geo_defects=%u\n",
            result, ctx.text_defects, ctx.geo_defects);
    return result;
}
