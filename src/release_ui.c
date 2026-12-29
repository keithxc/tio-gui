/* SPDX-License-Identifier: GPL-3.0-only */
#include "release_ui.h"
#include "dialog_layout.h"
#include "ui_adaptive_bar.h"
#include "ui_vertical_layout.h"
#include <math.h>
#ifndef N_
#define N_(id) id
#endif

typedef struct {
    GtkWindow *window, *dialog;
    TioReleaseChecker *checker;
    TioReleaseTranslate translate;
    gchar *locale;
    GHashTable *widgets;
    GtkWidget *pill, *banner, *menu;
    gulong changed;
    gboolean syncing, closed;
} ReleaseUi;

static ReleaseUi *state(GtkWindow *window)
{ return g_object_get_data(G_OBJECT(window), "tio-release-ui"); }
static const gchar *tr(ReleaseUi *ui, const gchar *id)
{ return ui->translate ? ui->translate(id) : id; }
static GtkWidget *remember(ReleaseUi *ui, const gchar *name, GtkWidget *widget)
{
    g_hash_table_insert(ui->widgets, (gpointer)name, widget);
    g_autofree gchar *css_name = g_strdup_printf("tio-update-%s", name);
    gtk_widget_set_name(widget, css_name);
    /* Dynamic release text is refreshed from the source, never reverse-mapped
     * into a gettext ID by the native backend's general retranslator. */
    g_object_set_data(G_OBJECT(widget), "user-content", GINT_TO_POINTER(1));
    return widget;
}
GtkWidget *tio_release_ui_widget(GtkWindow *window, const gchar *name)
{
    ReleaseUi *ui = state(window);
    return ui ? g_hash_table_lookup(ui->widgets, name) : NULL;
}
TioReleaseChecker *tio_release_ui_checker(GtkWindow *window)
{ ReleaseUi *ui = state(window); return ui ? ui->checker : NULL; }
static void label(ReleaseUi *ui, const gchar *name, const gchar *text)
{ gtk_label_set_text(GTK_LABEL(g_hash_table_lookup(ui->widgets, name)), text); }
static void button(ReleaseUi *ui, const gchar *name, const gchar *id)
{ gtk_button_set_label(GTK_BUTTON(g_hash_table_lookup(ui->widgets, name)), tr(ui, id)); }
static const gchar *level_id(TioReleaseLevel level)
{
    if (level == TIO_RELEASE_CRITICAL) return N_("Security / critical update");
    if (level == TIO_RELEASE_RECOMMENDED) return N_("Recommended update");
    return N_("Optional update");
}
static void level_class(GtkWidget *widget, TioReleaseLevel level)
{
    gtk_widget_remove_css_class(widget, "update-critical");
    gtk_widget_remove_css_class(widget, "update-recommended");
    gtk_widget_remove_css_class(widget, "update-optional");
    gtk_widget_add_css_class(widget, level == TIO_RELEASE_CRITICAL ? "update-critical" :
        level == TIO_RELEASE_RECOMMENDED ? "update-recommended" : "update-optional");
}
static gchar *published_date(ReleaseUi *ui, const gchar *published)
{
    if (!published || !*published) return g_strdup("—");
    g_autoptr(GDateTime) date = g_date_time_new_from_iso8601(published, NULL);
    if (!date) return g_strdup(published);
    /* Numeric calendar conventions follow the selected application language;
     * g_date_time_format's month names would follow the process's OS locale. */
    const gchar *format = "%m/%d/%Y";
    if (g_str_has_prefix(ui->locale, "zh") || g_str_has_prefix(ui->locale, "ja")) format = "%Y年%-m月%-d日";
    else if (g_str_has_prefix(ui->locale, "ko")) format = "%Y년 %-m월 %-d일";
    else if (g_str_has_prefix(ui->locale, "de")) format = "%-d.%-m.%Y";
    return g_date_time_format(date, format);
}
static void refresh(ReleaseUi *ui)
{
    if (ui->closed) return;
    const TioUpdateCache *cache = tio_release_checker_cache(ui->checker);
    const TioRelease *release = &cache->release;
    gboolean newer = tio_release_newer(release, TIO_GUI_VERSION);
    gboolean critical = newer && release->level == TIO_RELEASE_CRITICAL;
    gboolean ignored = tio_update_ignored(cache);
    const gchar *notice = tio_release_notice(release, ui->locale);
    if (!notice || !*notice) notice = tr(ui, "No release notice is available.");
    gtk_widget_set_visible(ui->pill, newer && !ignored && !critical);
    gtk_widget_set_visible(ui->banner, critical);
    gtk_widget_set_tooltip_text(ui->pill, tr(ui, level_id(release->level)));
    gtk_accessible_update_property(GTK_ACCESSIBLE(ui->pill),
        GTK_ACCESSIBLE_PROPERTY_LABEL, tr(ui, level_id(release->level)), -1);
    level_class(ui->pill, release->level);
    gtk_button_set_label(GTK_BUTTON(ui->menu), tr(ui, "Check for updates…"));
    gtk_label_set_xalign(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(ui->menu))), 0.0F);
    label(ui, "banner-badge", tr(ui, level_id(release->level)));
    label(ui, "banner-version", release->tag ? release->tag : "");
    label(ui, "banner-notice", notice);
    button(ui, "banner-open", N_("Open Release Page"));
    gtk_widget_set_sensitive(g_hash_table_lookup(ui->widgets, "banner-open"), tio_release_safe_url(release) != NULL);
    if (!ui->dialog) return;
    ui->syncing = TRUE;
    gtk_window_set_title(ui->dialog, tr(ui, "Software updates"));
    label(ui, "privacy", tr(ui, "Checks GitHub Releases (keithxc/tio-gui) for the latest version; no telemetry is sent."));
    label(ui, "current-caption", tr(ui, "Current version"));
    label(ui, "latest-caption", tr(ui, "Latest version"));
    label(ui, "published-caption", tr(ui, "Published"));
    label(ui, "current", TIO_GUI_VERSION);
    label(ui, "latest", release->tag ? release->tag : tr(ui, "Not checked yet"));
    g_autofree gchar *published = published_date(ui, release->published);
    label(ui, "published", published);
    gtk_widget_set_tooltip_text(g_hash_table_lookup(ui->widgets, "published"), release->published);
    label(ui, "badge", tr(ui, level_id(release->level)));
    level_class(g_hash_table_lookup(ui->widgets, "badge"), release->level);
    gtk_widget_set_visible(g_hash_table_lookup(ui->widgets, "badge"), release->tag != NULL);
    label(ui, "notice", notice);
    gtk_widget_set_visible(g_hash_table_lookup(ui->widgets, "notice"), release->tag != NULL);
    label(ui, "install-hint", tr(ui, "Update using your original installation method (package manager, installer or app bundle)."));
    label(ui, "critical-hint", tr(ui, "Critical updates cannot be ignored."));
    gtk_widget_set_visible(g_hash_table_lookup(ui->widgets, "critical-hint"), critical);
    GtkCheckButton *automatic = g_hash_table_lookup(ui->widgets, "auto");
    gtk_check_button_set_label(automatic, tr(ui, "Automatically check for updates"));
    GtkWidget *auto_label = gtk_check_button_get_child(automatic);
    if (GTK_IS_LABEL(auto_label)) tio_dialog_wrap(GTK_LABEL(auto_label));
    gtk_check_button_set_active(automatic, cache->auto_check_updates);
    TioCheckStatus status = tio_release_checker_status(ui->checker);
    const gchar *status_id = status == TIO_CHECK_BUSY ? N_("Checking for updates…") :
        status == TIO_CHECK_ERROR ? N_("Could not check for updates. Try again later.") :
        newer ? N_("A new version is available.") : status == TIO_CHECK_OK ? N_("You are up to date.") : N_("Not checked yet");
    label(ui, "status", tr(ui, status_id));
    button(ui, "check", N_("Check Now")); button(ui, "open", N_("Open Release Page"));
    button(ui, "ignore", ignored ? N_("Restore Ignored Notice") : N_("Ignore This Version"));
    button(ui, "close", N_("Close"));
    gtk_widget_set_sensitive(g_hash_table_lookup(ui->widgets, "check"), status != TIO_CHECK_BUSY);
    gtk_widget_set_sensitive(g_hash_table_lookup(ui->widgets, "open"), tio_release_safe_url(release) != NULL);
    gtk_widget_set_visible(g_hash_table_lookup(ui->widgets, "ignore"), newer && !critical);
    ui->syncing = FALSE;
}
static void changed(TioReleaseChecker *checker, gpointer data)
{ (void)checker; ReleaseUi *ui = state(data); if (ui) refresh(ui); }
static void open_release(GtkButton *b, gpointer data)
{
    (void)b; ReleaseUi *ui = data;
    const gchar *url = tio_release_safe_url(&tio_release_checker_cache(ui->checker)->release);
    if (!url) return;
    GtkUriLauncher *launcher = gtk_uri_launcher_new(url);
    gtk_uri_launcher_launch(launcher, ui->dialog && gtk_widget_get_visible(GTK_WIDGET(ui->dialog)) ? ui->dialog : ui->window,
                            NULL, NULL, NULL);
    g_object_unref(launcher);
}
static void show_clicked(GtkButton *b, gpointer data)
{
    GtkWidget *ancestor = gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_POPOVER);
    if (ancestor) gtk_popover_popdown(GTK_POPOVER(ancestor));
    tio_release_ui_show(GTK_WINDOW(data));
}
static void check_now(GtkButton *b, gpointer data)
{ (void)b; tio_release_checker_check(((ReleaseUi *)data)->checker, TRUE); }
static void ignore_version(GtkButton *b, gpointer data)
{
    (void)b; ReleaseUi *ui = data;
    tio_release_checker_set_ignored(ui->checker, !tio_update_ignored(tio_release_checker_cache(ui->checker)));
}
static void auto_changed(GtkCheckButton *b, gpointer data)
{
    ReleaseUi *ui = data;
    if (!ui->syncing) tio_release_checker_set_auto(ui->checker, gtk_check_button_get_active(b));
}
static void close_dialog(GtkButton *b, gpointer data)
{ (void)b; gtk_window_close(GTK_WINDOW(data)); }
static GtkWidget *new_label(ReleaseUi *ui, const gchar *name)
{
    GtkWidget *widget = remember(ui, name, gtk_label_new(NULL));
    tio_dialog_wrap(GTK_LABEL(widget)); return widget;
}
static GtkWidget *new_button(ReleaseUi *ui, const gchar *name, GCallback callback)
{
    GtkWidget *widget = remember(ui, name, gtk_button_new());
    if (callback) g_signal_connect(widget, "clicked", callback, ui);
    return widget;
}
static void create_dialog(ReleaseUi *ui)
{
    ui->dialog = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    remember(ui, "dialog", GTK_WIDGET(ui->dialog));
    gtk_window_set_transient_for(ui->dialog, ui->window);
    gtk_window_set_destroy_with_parent(ui->dialog, TRUE);
    gtk_window_set_hide_on_close(ui->dialog, TRUE);
    gtk_window_set_default_size(ui->dialog, 540, 380);
    GtkWidget *root = tio_ui_vertical(8);
    gtk_widget_add_css_class(root, "tio-update-dialog");
    gtk_widget_set_margin_top(root, 16); gtk_widget_set_margin_bottom(root, 16);
    gtk_widget_set_margin_start(root, 16); gtk_widget_set_margin_end(root, 16);
    GtkWidget *status = new_label(ui, "status");
    gtk_widget_add_css_class(status, "tio-update-status");
    gtk_box_append(GTK_BOX(root), status);
    GtkWidget *badge = new_label(ui, "badge");
    gtk_widget_add_css_class(badge, "tio-update-badge");
    gtk_widget_set_halign(badge, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(root), badge);
    GtkWidget *metadata = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(metadata), 16);
    gtk_grid_set_row_spacing(GTK_GRID(metadata), 4);
    gtk_box_append(GTK_BOX(root), metadata);
    const gchar *fields[] = {"current", "latest", "published"};
    for (guint i = 0; i < G_N_ELEMENTS(fields); i++) {
        /* Store only static keys: the hash table's keys outlive this scope. */
        const gchar *captions[] = {"current-caption", "latest-caption", "published-caption"};
        GtkWidget *heading = new_label(ui, captions[i]);
        gtk_widget_add_css_class(heading, "tio-update-caption");
        gtk_widget_set_valign(heading, GTK_ALIGN_START);
        gtk_grid_attach(GTK_GRID(metadata), heading, 0, (int)i, 1, 1);
        GtkWidget *value = new_label(ui, fields[i]);
        gtk_label_set_selectable(GTK_LABEL(value), TRUE);
        gtk_widget_set_hexpand(value, TRUE);
        gtk_widget_set_valign(value, GTK_ALIGN_START);
        gtk_grid_attach(GTK_GRID(metadata), value, 1, (int)i, 1, 1);
    }
    gtk_box_append(GTK_BOX(root), new_label(ui, "notice"));
    gtk_box_append(GTK_BOX(root), new_label(ui, "install-hint"));
    gtk_box_append(GTK_BOX(root), new_label(ui, "critical-hint"));
    gtk_box_append(GTK_BOX(root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(root), new_label(ui, "privacy"));
    GtkWidget *automatic = remember(ui, "auto", gtk_check_button_new());
    g_signal_connect(automatic, "toggled", G_CALLBACK(auto_changed), ui);
    gtk_box_append(GTK_BOX(root), automatic);
    GtkWidget *bank = tio_dialog_bank();
    tio_dialog_bank_append(bank, new_button(ui, "check", G_CALLBACK(check_now)));
    tio_dialog_bank_append(bank, new_button(ui, "open", G_CALLBACK(open_release)));
    tio_dialog_bank_append(bank, new_button(ui, "ignore", G_CALLBACK(ignore_version)));
    GtkWidget *close = new_button(ui, "close", NULL);
    g_signal_connect(close, "clicked", G_CALLBACK(close_dialog), ui->dialog);
    tio_dialog_bank_append(bank, close); gtk_box_append(GTK_BOX(root), bank);
    tio_dialog_scroll_content(ui->dialog, root);
    GtkWidget *scroll = gtk_window_get_child(ui->dialog);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
}
void tio_release_ui_show(GtkWindow *window)
{
    ReleaseUi *ui = state(window); if (!ui || ui->closed) return;
    if (!ui->dialog) create_dialog(ui);
    refresh(ui);
    if (!gtk_widget_get_realized(GTK_WIDGET(ui->dialog))) {
        GtkWidget *scroll = gtk_window_get_child(ui->dialog);
        GtkWidget *vp = scroll ? gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scroll)) : NULL;
        GtkWidget *content = GTK_IS_VIEWPORT(vp) ? gtk_viewport_get_child(GTK_VIEWPORT(vp)) : vp;
        if (content) {
            int nat_h = 0;
            gtk_widget_measure(content, GTK_ORIENTATION_VERTICAL, 520, NULL, &nat_h, NULL, NULL);
            if (nat_h > 0) gtk_window_set_default_size(ui->dialog, 540, nat_h + 64);
        }
        tio_adaptive_window_clamp_min(ui->dialog);
    }
    gtk_window_present(ui->dialog);
    const gchar *fields[] = {"current", "latest", "published"};
    for (guint i = 0; i < G_N_ELEMENTS(fields); i++)
        gtk_label_select_region(GTK_LABEL(g_hash_table_lookup(ui->widgets, fields[i])), 0, 0);
    GtkWidget *focus = g_hash_table_lookup(ui->widgets, "check");
    if (!gtk_widget_get_sensitive(focus)) focus = g_hash_table_lookup(ui->widgets, "close");
    gtk_window_set_focus(ui->dialog, focus);
}
void tio_release_ui_set_language(GtkWindow *window, const gchar *locale)
{
    ReleaseUi *ui = state(window); if (!ui) return;
    if (!locale || !*locale || !g_strcmp0(locale, "system")) locale = g_get_language_names()[0];
    g_free(ui->locale); ui->locale = g_strdup(locale); refresh(ui);
}
static void move_banner(GtkNotebook *notebook, GtkWidget *page, guint index, gpointer data)
{
    (void)notebook; (void)index; ReleaseUi *ui = state(data);
    if (!ui || ui->closed || !GTK_IS_BOX(page)) return;
    GtkWidget *parent = gtk_widget_get_parent(ui->banner);
    if (parent == page) return;
    if (GTK_IS_BOX(parent)) gtk_box_remove(GTK_BOX(parent), ui->banner);
    gtk_box_prepend(GTK_BOX(page), ui->banner);
}
static void page_added(GtkNotebook *notebook, GtkWidget *page, guint index, gpointer data)
{
    int current = gtk_notebook_get_current_page(notebook);
    if (current < 0 || current == (int)index) move_banner(notebook, page, index, data);
}
static void window_destroyed(GtkWidget *window, gpointer data)
{
    (void)window; ReleaseUi *ui = data; ui->closed = TRUE;
    if (ui->changed) { g_signal_handler_disconnect(ui->checker, ui->changed); ui->changed = 0; }
    if (ui->dialog) gtk_window_destroy(ui->dialog);
}
static void free_ui(gpointer data)
{
    ReleaseUi *ui = data;
    if (ui->changed) g_signal_handler_disconnect(ui->checker, ui->changed);
    g_clear_object(&ui->dialog); g_clear_object(&ui->checker);
    g_clear_object(&ui->banner); g_clear_object(&ui->pill); g_clear_object(&ui->menu);
    g_hash_table_unref(ui->widgets); g_free(ui->locale); g_free(ui);
}
static void install_css(GdkDisplay *display)
{
    if (g_object_get_data(G_OBJECT(display), "tio-release-css")) return;
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css,
        ".tio-update-badge { border-radius: 999px; padding: 3px 10px; border: 1px solid @tio_key_border; font-weight: 600; }"
        ".tio-update-badge.update-optional { background: @tio_deck_top; color: @tio_muted; }"
        ".tio-update-badge.update-recommended, button.tio-update-pill.update-recommended { background: alpha(@tio_accent, .18); color: @tio_ink; border-color: @tio_focus; }"
        "button.tio-update-pill.update-recommended .tio-update-glyph { color: @tio_focus; }"
        ".tio-update-badge.update-critical { background: @tio_error; color: @tio_card; border-color: @tio_error; }"
        ".tio-update-banner { background: alpha(@tio_error, .13); border-bottom: 1px solid @tio_error; padding: 8px 12px; color: @tio_ink; }"
        ".tio-update-dialog { background: @tio_card; color: @tio_ink; }"
        ".tio-update-status { font-size: 1.1em; font-weight: 700; }"
        ".tio-update-caption, #tio-update-privacy, #tio-update-install-hint { color: @tio_muted; }"
        "button.tio-update-pill { border-radius: 12px; }");
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    g_object_set_data_full(G_OBJECT(display), "tio-release-css", css, g_object_unref);
}
/* The tiny chrome glyph is painted locally: portable app bundles need no
 * optional icon-theme asset to expose an available update. */
static void draw_update(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
    (void)data;
    GdkRGBA color;
    gtk_widget_get_color(GTK_WIDGET(area), &color);
    cairo_set_source_rgba(cr, color.red, color.green, color.blue, color.alpha);
    cairo_translate(cr, width / 2.0, height / 2.0);
    double scale = MIN(width, height) / 18.0;
    cairo_scale(cr, scale, scale);
    cairo_set_line_width(cr, 1.6); cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_arc(cr, 0, 0, 7, 0, 2 * G_PI); cairo_stroke(cr);
    cairo_move_to(cr, 0, 4); cairo_line_to(cr, 0, -4);
    cairo_move_to(cr, -3, -1); cairo_line_to(cr, 0, -4); cairo_line_to(cr, 3, -1);
    cairo_stroke(cr);
}
GtkWidget *tio_release_ui_menu_button(GtkWindow *window)
{ ReleaseUi *ui = state(window); return ui ? ui->menu : NULL; }
void tio_release_ui_attach(GtkWindow *window, GtkWidget *notebook,
                           GtkWidget *header_actions, const gchar *locale,
                           TioReleaseTranslate translate)
{
    if (state(window)) return;
    ReleaseUi *ui = g_new0(ReleaseUi, 1);
    if (!locale || !*locale || !g_strcmp0(locale, "system")) locale = g_get_language_names()[0];
    ui->window = window; ui->locale = g_strdup(locale); ui->translate = translate;
    ui->widgets = g_hash_table_new(g_str_hash, g_str_equal);
    ui->checker = tio_release_checker_new();
    g_object_set_data_full(G_OBJECT(window), "tio-release-ui", ui, free_ui);
    ui->menu = g_object_ref_sink(remember(ui, "menu", gtk_button_new()));
    gtk_widget_add_css_class(ui->menu, "flat"); gtk_widget_add_css_class(ui->menu, "menu-item");
    g_signal_connect(ui->menu, "clicked", G_CALLBACK(show_clicked), window);
    ui->pill = g_object_ref_sink(remember(ui, "pill", gtk_button_new()));
    GtkWidget *glyph = gtk_drawing_area_new();
    gtk_widget_add_css_class(glyph, "tio-update-glyph");
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(glyph), 18);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(glyph), 18);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(glyph), draw_update, NULL, NULL);
    gtk_button_set_child(GTK_BUTTON(ui->pill), glyph);
    gtk_widget_add_css_class(ui->pill, "tio-update-pill");
    g_signal_connect(ui->pill, "clicked", G_CALLBACK(show_clicked), window);
    tio_adaptive_bar_append(header_actions, ui->pill, 1000);
    ui->banner = g_object_ref_sink(remember(ui, "banner", tio_ui_vertical(4)));
    gtk_widget_add_css_class(ui->banner, "tio-update-banner");
    GtkWidget *row = tio_adaptive_wrap_box_new(8);
    GtkWidget *badge = new_label(ui, "banner-badge");
    gtk_widget_add_css_class(badge, "tio-update-badge");
    level_class(badge, TIO_RELEASE_CRITICAL);
    gtk_box_append(GTK_BOX(row), badge);
    gtk_box_append(GTK_BOX(row), new_label(ui, "banner-version"));
    gtk_box_append(GTK_BOX(row), new_button(ui, "banner-open", G_CALLBACK(open_release)));
    gtk_box_append(GTK_BOX(ui->banner), row);
    gtk_box_append(GTK_BOX(ui->banner), new_label(ui, "banner-notice"));
    g_signal_connect_object(notebook, "switch-page", G_CALLBACK(move_banner), window, 0);
    g_signal_connect_object(notebook, "page-added", G_CALLBACK(page_added), window, 0);
    int page = gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook));
    if (page >= 0) move_banner(GTK_NOTEBOOK(notebook), gtk_notebook_get_nth_page(GTK_NOTEBOOK(notebook), page), (guint)page, window);
    ui->changed = g_signal_connect(ui->checker, "changed", G_CALLBACK(changed), window);
    g_signal_connect(window, "destroy", G_CALLBACK(window_destroyed), ui);
    install_css(gtk_widget_get_display(GTK_WIDGET(window))); refresh(ui);
    tio_release_checker_start(ui->checker);
}
