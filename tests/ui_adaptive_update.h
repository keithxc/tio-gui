/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "release_ui.h"

/* Included after the shared production-fixture helpers by both backends.
 * Markers locate real controls; they never substitute test-only widgets. */
static GtkWidget *matrix_update_widget(GtkWindow *window, const char *key)
{
    GtkWidget *widget = tio_release_ui_widget(window, key);
    if (!widget) g_error("Updater did not expose its production '%s' widget", key);
    return widget;
}

static void matrix_update_hidden(GtkWindow *window, const char *key)
{
    GtkWidget *widget = tio_release_ui_widget(window, key);
    if (widget) {
        /* A closed overflow/dialog ancestor must not make a still-enabled
         * notice appear to satisfy the production visibility contract. */
        g_assert_false(gtk_widget_get_visible(widget));
        g_assert_false(gtk_widget_get_mapped(widget));
    }
}

static GtkWidget *matrix_update_shown(GtkWindow *window, const char *key)
{
    GtkWidget *widget = matrix_update_widget(window, key);
    matrix_mapped(widget);
    g_assert_true(gtk_widget_is_visible(widget));
    return widget;
}

static gboolean matrix_update_has_text(GtkWidget *root, const char *needle)
{
    if (GTK_IS_LABEL(root) && strstr(gtk_label_get_text(GTK_LABEL(root)), needle)) return TRUE;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c))
        if (matrix_update_has_text(c, needle)) return TRUE;
    return FALSE;
}

static void matrix_update_text(GtkWindow *window, const char *key, const char *needle)
{
    g_assert_nonnull(needle);
    g_assert_cmpstr(needle, !=, "");
    g_assert_true(matrix_update_has_text(matrix_update_shown(window, key), needle));
}

static void matrix_update_button(GtkWindow *window, const char *key)
{
    GtkWidget *button = matrix_update_shown(window, key);
    g_assert_true(GTK_IS_BUTTON(button));
    g_assert_true(gtk_widget_is_sensitive(button));
}

static const struct { const char *locale, *text; } matrix_update_notices[] = {
    {"en", "Reconnect safely after installing this update to protect recorded serial data."},
    {"zh_CN", "安装此更新后请安全地重新连接，以保护已经录制的串口数据。"},
    {"zh_TW", "安裝此更新後請安全地重新連線，以保護已經錄製的序列埠資料。"},
    {"ja", "記録したシリアルデータを保護するため、更新後に安全に再接続してください。"},
    {"ko", "기록된 직렬 데이터를 보호하려면 업데이트를 설치한 후 안전하게 다시 연결하세요."},
    {"de", "Nach der Installation bitte sicher neu verbinden, um aufgezeichnete serielle Daten zu schützen."}
};

static const char *matrix_update_notice(const char *locale)
{
    for (guint i = 0; i < G_N_ELEMENTS(matrix_update_notices); ++i)
        if (!strcmp(locale, matrix_update_notices[i].locale)) return matrix_update_notices[i].text;
    return matrix_update_notices[0].text;
}

static char *matrix_update_json(const char *tag, const char *level)
{
    /* Fixture strings have no JSON metacharacters. Encode the line breaks in
     * the remote Markdown body, rather than injecting notices into labels. */
    GString *json = g_string_new(NULL);
    g_string_append_printf(json, "{\"tag_name\":\"%s\",\"draft\":false,\"prerelease\":false,"
        "\"html_url\":\"https://github.com/keithxc/tio-gui/releases/tag/%s\","
        "\"published_at\":\"2026-12-12T04:00:00Z\",\"name\":\"Serial reliability update\","
        "\"body\":\"<!-- tio-gui-update\\nlevel: %s", tag, tag, level);
    for (guint i = 0; i < G_N_ELEMENTS(matrix_update_notices); ++i)
        g_string_append_printf(json, "\\nnotice.%s: %s", matrix_update_notices[i].locale,
                               matrix_update_notices[i].text);
    g_string_append(json, "\\n-->\\nSerial reliability improvements.\"}");
    return g_string_free(json, FALSE);
}

static void matrix_update_simulate(GtkWindow *window, const char *tag, const char *level)
{
    TioReleaseChecker *checker = tio_release_ui_checker(window);
    g_assert_nonnull(checker);
    g_autofree char *json = matrix_update_json(tag, level);
    /* This production hook is explicitly memory-only: no HTTP, browser,
     * settings edits or replacement update widgets belong in this fixture. */
    tio_release_checker_simulate(checker, json);
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_OK);
    const TioRelease *release = &tio_release_checker_cache(checker)->release;
    g_assert_cmpstr(release->tag, ==, tag);
    TioReleaseLevel expected = !strcmp(level, "critical") ? TIO_RELEASE_CRITICAL :
        !strcmp(level, "recommended") ? TIO_RELEASE_RECOMMENDED : TIO_RELEASE_OPTIONAL;
    g_assert_cmpint(release->level, ==, expected);
    matrix_spin(2);
}

static void matrix_update_reset(GtkWindow *window)
{
    matrix_update_simulate(window, "v0.0.0", "optional");
    matrix_update_hidden(window, "pill");
    matrix_update_hidden(window, "banner");
}

static void matrix_update_height(GtkWidget *terminal, int expected)
{
    matrix_mapped(terminal);
    g_assert_cmpint(gtk_widget_get_height(terminal), ==, expected);
}

static void matrix_update_close(GtkWidget *dialog)
{
    /* Production retains this hide-on-close dialog. Destroying its widget
     * directly would bypass its lifetime contract and leave stale markers. */
    gtk_window_close(GTK_WINDOW(dialog));
    matrix_spin(2);
    g_assert_false(gtk_widget_get_mapped(dialog));
}

static GtkWidget *matrix_update_pill(GtkWindow *window)
{
    GtkWidget *pill = matrix_update_widget(window, "pill");
    g_assert_true(gtk_widget_get_visible(pill));
    GtkWidget *popup = gtk_widget_get_ancestor(pill, GTK_TYPE_POPOVER);
    if (popup && !gtk_widget_get_mapped(popup))
        matrix_open_menu(gtk_widget_get_parent(popup));
    matrix_update_button(window, "pill");
    return popup ? popup : GTK_WIDGET(window);
}

static GtkWidget *matrix_update_pill_capture(GtkWindow *window, const char *state,
                                           MatrixInspect inspect, gpointer data)
{
    /* Settle the production bar before discovering the pill's current parent.
     * A newly visible pill may move into overflow on the second allocation. */
    matrix_inspect(GTK_WIDGET(window), state, inspect, data);
    GtkWidget *surface = matrix_update_pill(window);
    if (GTK_IS_POPOVER(surface)) {
        g_autofree char *overflow_state = g_strdup_printf("%s-overflow", state);
        matrix_inspect(surface, overflow_state, inspect, data);
    }
    return surface;
}

static void matrix_update_reveal(GtkWindow *window, const char *key)
{
    GtkWidget *widget = matrix_update_shown(window, key);
    for (GtkWidget *p = gtk_widget_get_parent(widget); p; p = gtk_widget_get_parent(p)) {
        if (!GTK_IS_SCROLLED_WINDOW(p)) continue;
        GtkWidget *viewport = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(p));
        GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p));
        const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
        graphene_rect_t bounds;
        do {
            matrix_spin(5);
            g_assert_true(gtk_widget_compute_bounds(widget, viewport, &bounds));
            double height = gtk_widget_get_height(viewport);
            if (bounds.origin.y >= -.5 && bounds.origin.y + bounds.size.height <= height + .5) break;
            gtk_adjustment_set_value(adjustment, gtk_adjustment_get_value(adjustment) +
                bounds.origin.y + bounds.size.height / 2 - height / 2);
        } while (g_get_monotonic_time() < deadline);
        g_assert_cmpfloat(bounds.origin.y, >=, -.5);
        g_assert_cmpfloat(bounds.origin.y + bounds.size.height, <=, gtk_widget_get_height(viewport) + .5);
    }
}

static GtkWidget *matrix_update_dialog(GtkWindow *window, const char *state,
                                     MatrixInspect inspect, gpointer data)
{
    GtkWidget *dialog = matrix_update_shown(window, "dialog");
    g_assert_true(GTK_IS_WINDOW(dialog));
    g_assert_true(gtk_window_get_transient_for(GTK_WINDOW(dialog)) == window);
    matrix_update_reveal(window, strstr(state, "-ignored-dialog") || strstr(state, "-restore-dialog") ? "ignore" : "status");
    matrix_dialog(dialog, window, state, inspect, data);
    matrix_update_button(window, "check");
    matrix_update_button(window, "open");
    GtkWidget *automatic = matrix_update_shown(window, "auto");
    g_assert_true(GTK_IS_CHECK_BUTTON(automatic));
    matrix_update_text(window, "current", TIO_GUI_VERSION);
    matrix_update_text(window, "published", "2026");
    g_assert_cmpstr(gtk_widget_get_tooltip_text(matrix_update_widget(window, "published")),
                    ==, "2026-12-12T04:00:00Z");
    g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(matrix_update_widget(window, "check"))), ==, _("Check Now"));
    g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(matrix_update_widget(window, "open"))), ==, _("Open Release Page"));
    g_assert_cmpstr(gtk_check_button_get_label(GTK_CHECK_BUTTON(automatic)), ==, _("Automatically check for updates"));
    return dialog;
}

static void matrix_update_actions(GtkWindow *window, const char *state, MatrixInspect inspect, gpointer data)
{
    /* At large fonts the real dialog scrolls. Audit its action bank as well
     * as its notice, and reveal controls before exercising their handlers. */
    const char *last = gtk_widget_get_visible(matrix_update_widget(window, "ignore")) ? "ignore" : "open";
    matrix_update_reveal(window, last);
    matrix_dialog(matrix_update_widget(window, "dialog"), window, state, inspect, data);
}

static void matrix_update_available(GtkWindow *window, GtkWidget *terminal, const char *locale,
                                    const char *level, int height, MatrixInspect inspect, gpointer data)
{
    matrix_update_simulate(window, "v99.88.77", level);
    g_autofree char *state = g_strdup_printf("update-%s-pill", level);
    matrix_update_pill_capture(window, state, inspect, data);
    matrix_update_height(terminal, height);
    matrix_update_button(window, "pill");
    matrix_update_hidden(window, "banner");
    matrix_click(matrix_update_widget(window, "pill"));
    g_free(state); state = g_strdup_printf("update-%s-dialog", level);
    GtkWidget *dialog = matrix_update_dialog(window, state, inspect, data);
    matrix_update_text(window, "latest", "99.88.77");
    matrix_update_text(window, "notice", matrix_update_notice(locale));
    matrix_update_text(window, "status", _("A new version is available."));
    matrix_update_text(window, "badge", !strcmp(level, "recommended") ? _("Recommended update") : _("Optional update"));
    matrix_update_button(window, "ignore");
    g_autofree char *ignore_label = g_strdup(gtk_button_get_label(GTK_BUTTON(matrix_update_widget(window, "ignore"))));
    g_assert_nonnull(ignore_label);
    g_assert_cmpstr(ignore_label, ==, _("Ignore This Version"));
    g_free(state); state = g_strdup_printf("update-%s-actions", level);
    matrix_update_actions(window, state, inspect, data);
    matrix_click(matrix_update_widget(window, "ignore"));
    g_assert_true(tio_update_ignored(tio_release_checker_cache(tio_release_ui_checker(window))));
    g_free(state); state = g_strdup_printf("update-%s-ignored-dialog", level);
    matrix_update_dialog(window, state, inspect, data);
    matrix_update_hidden(window, "pill");
    matrix_update_hidden(window, "banner");
    /* Ignore becomes Restore through the actual production handler. */
    matrix_update_button(window, "ignore");
    g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(matrix_update_widget(window, "ignore"))), ==, _("Restore Ignored Notice"));
    matrix_update_close(dialog);
    g_free(state); state = g_strdup_printf("update-%s-ignored", level);
    matrix_inspect(GTK_WIDGET(window), state, inspect, data);
    matrix_update_height(terminal, height);
    matrix_update_hidden(window, "pill");
    tio_release_ui_show(window);
    g_free(state); state = g_strdup_printf("update-%s-restore-dialog", level);
    dialog = matrix_update_dialog(window, state, inspect, data);
    g_assert_true(tio_update_ignored(tio_release_checker_cache(tio_release_ui_checker(window))));
    matrix_click(matrix_update_widget(window, "ignore"));
    g_assert_false(tio_update_ignored(tio_release_checker_cache(tio_release_ui_checker(window))));
    g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(matrix_update_widget(window, "ignore"))), ==, ignore_label);
    matrix_update_close(dialog);
    g_free(state); state = g_strdup_printf("update-%s-restored", level);
    GtkWidget *surface = matrix_update_pill_capture(window, state, inspect, data);
    matrix_update_height(terminal, height);
    if (GTK_IS_POPOVER(surface)) matrix_close_popup(surface);
}

static void matrix_updates(GtkWindow *window, GtkWidget *terminal, const char *locale,
                           MatrixInspect inspect, gpointer data)
{
    matrix_inspect(GTK_WIDGET(window), "update-baseline", inspect, data);
    int height = gtk_widget_get_height(terminal);
    matrix_update_reset(window);
    matrix_inspect(GTK_WIDGET(window), "update-up-to-date", inspect, data);
    matrix_update_height(terminal, height);
    GtkWidget *tools = matrix_find(GTK_WIDGET(window), "Tools", TRUE);
    GtkWidget *popover = matrix_open_menu(tools);
    GtkWidget *entry = matrix_update_shown(window, "menu");
    g_assert_true(gtk_widget_is_ancestor(entry, popover));
    matrix_click(entry);
    if (g_getenv("TIO_ADAPTIVE_PROOF_DIR")) {
        /* Capture the shipping dialog size before applying the matrix width. */
        matrix_update_simulate(window, "v99.88.77", "recommended");
        matrix_inspect(matrix_update_shown(window, "dialog"), "update-dialog-default", inspect, data);
        matrix_update_reset(window);
    }
    GtkWidget *dialog = matrix_update_dialog(window, "update-up-to-date-dialog", inspect, data);
    matrix_update_text(window, "latest", "0.0.0");
    matrix_update_text(window, "status", _("You are up to date."));
    matrix_update_hidden(window, "ignore");
    GtkCheckButton *automatic = GTK_CHECK_BUTTON(matrix_update_shown(window, "auto"));
    gboolean original_auto = gtk_check_button_get_active(automatic);
    matrix_update_reveal(window, "auto");
    gtk_check_button_set_active(automatic, !original_auto);
    g_assert_cmpint(tio_release_checker_cache(tio_release_ui_checker(window))->auto_check_updates, ==, !original_auto);
    matrix_update_actions(window, "update-auto-toggled", inspect, data);
    gtk_check_button_set_active(automatic, original_auto);
    g_assert_cmpint(tio_release_checker_cache(tio_release_ui_checker(window))->auto_check_updates, ==, original_auto);
    matrix_update_reveal(window, "check");
    matrix_click(matrix_update_widget(window, "check"));
    g_assert_cmpint(tio_release_checker_status(tio_release_ui_checker(window)), ==, TIO_CHECK_OK);
    matrix_update_close(dialog);
    matrix_update_available(window, terminal, locale, "optional", height, inspect, data);
    matrix_update_available(window, terminal, locale, "recommended", height, inspect, data);
    matrix_update_simulate(window, "v99.88.77", "critical");
    matrix_inspect(GTK_WIDGET(window), "update-critical-banner", inspect, data);
    matrix_update_shown(window, "banner");
    matrix_update_text(window, "banner", matrix_update_notice(locale));
    matrix_update_hidden(window, "pill");
    matrix_update_text(window, "banner-badge", _("Security / critical update"));
    matrix_update_text(window, "banner-version", "99.88.77");
    matrix_update_button(window, "banner-open");
    tio_release_ui_show(window);
    dialog = matrix_update_dialog(window, "update-critical-dialog", inspect, data);
    matrix_update_text(window, "latest", "99.88.77");
    matrix_update_text(window, "notice", matrix_update_notice(locale));
    matrix_update_text(window, "badge", _("Security / critical update"));
    matrix_update_text(window, "status", _("A new version is available."));
    matrix_update_hidden(window, "ignore");
    tio_release_checker_set_ignored(tio_release_ui_checker(window), TRUE);
    g_assert_false(tio_update_ignored(tio_release_checker_cache(tio_release_ui_checker(window))));
    matrix_update_actions(window, "update-critical-actions", inspect, data);
    matrix_update_close(dialog);
    matrix_inspect(GTK_WIDGET(window), "update-critical-persistent", inspect, data);
    matrix_update_shown(window, "banner");
    matrix_update_reset(window);
    matrix_inspect(GTK_WIDGET(window), "update-reset", inspect, data);
    matrix_update_height(terminal, height);
}
