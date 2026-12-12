/* SPDX-License-Identifier: GPL-3.0-only */
#include "compare_layout.h"
#include "native_console_private.h"
#include "release_ui.h"
#include "serial_tools.h"
#include "dialog_layout.h"
#include "ui_vertical_layout.h"

static void replay_clicked(GtkButton *b, gpointer data) { (void)b; App *app = data; tio_analyzer_open_replay(app->window); }
typedef struct { App *app; GtkTextView *text; GtkLabel *status; } HighlightEditor;
static void highlight_rules_save(GtkButton *button, gpointer data)
{
    (void)button; HighlightEditor *editor = data;
    GtkTextIter begin, end;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(editor->text);
    gtk_text_buffer_get_bounds(buffer, &begin, &end);
    g_autofree gchar *ini = gtk_text_buffer_get_text(buffer, &begin, &end, FALSE);
    g_autoptr(GError) error = NULL;
    for (guint i = 0; i < editor->app->tabs->len; ++i) {
        TioTab *tab = g_ptr_array_index(editor->app->tabs, i);
        if (!tio_highlighter_rules(tab->highlighter, ini, &error)) { gtk_label_set_text(editor->status, error->message); return; }
    }
    g_free(editor->app->settings.highlight_rules);
    editor->app->settings.highlight_rules = g_strdup(ini);
    if (!tio_native_console_save(editor->app, &error)) gtk_label_set_text(editor->status, error->message);
    else gtk_label_set_text(editor->status, _("Saved for all sessions; applies to incoming lines"));
}
static void on_highlight_rules(GtkButton *button, gpointer data)
{
    (void)button; App *app = data;
    GtkWidget *window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window), _("Custom highlight rules"));
    gtk_window_set_transient_for(GTK_WINDOW(window), GTK_WINDOW(app->window));
    gtk_window_set_destroy_with_parent(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), 650, 460);
    HighlightEditor *editor = g_new0(HighlightEditor, 1); editor->app = app;
    g_object_set_data_full(G_OBJECT(window), "highlight-editor", editor, g_free);
    GtkWidget *box = tio_ui_vertical(8);
    gtk_widget_set_margin_start(box, 12); gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 12); gtk_widget_set_margin_bottom(box, 12);
    tio_dialog_scroll_content(GTK_WINDOW(window), box);
    GtkWidget *hint = gtk_label_new(_("Add up to 32 [rule:name] sections with pattern, color and optional bold=true. Rules are case-insensitive with bounded regex matching. Clear the text to reset. Included in configuration exports."));
    tio_dialog_wrap(GTK_LABEL(hint)); gtk_box_append(GTK_BOX(box), hint);
    editor->text = GTK_TEXT_VIEW(gtk_text_view_new());
    gtk_text_view_set_monospace(editor->text, TRUE);
    const char *text = app->settings.highlight_rules;
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(editor->text), text && *text ? text :
        "[rule:board-alert]\npattern=OVERCURRENT|WATCHDOG\ncolor=#ff6699\nbold=true\n", -1);
    GtkWidget *scroll = gtk_scrolled_window_new(); gtk_widget_set_vexpand(scroll, TRUE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 460);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(editor->text));
    gtk_box_append(GTK_BOX(box), scroll);
    editor->status = GTK_LABEL(gtk_label_new("")); tio_dialog_wrap(editor->status);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(editor->status));
    GtkWidget *save = gtk_button_new_with_label(_("Validate and save"));
    g_signal_connect(save, "clicked", G_CALLBACK(highlight_rules_save), editor);
    gtk_box_append(GTK_BOX(box), save);
    tio_adaptive_window_clamp_min(GTK_WINDOW(window));
    gtk_window_present(GTK_WINDOW(window));
}

typedef struct {
    GWeakRef parent;
    GArray *ids;
    GtkPaned *paned;
    GtkDropDown *sessions[2];
    GtkTextView *views[2];
    GtkCheckButton *follow;
    GtkEntry *filter;
    guint timer, selected[2];
    guint64 revisions[2];
    gchar *last_filter;
} SessionCompare;

static gboolean compare_refresh(gpointer data)
{
    SessionCompare *compare = data;
    tio_compare_update_layout(compare->paned);
    if (!gtk_check_button_get_active(compare->follow)) return G_SOURCE_CONTINUE;
    g_autoptr(GtkWindow) parent = g_weak_ref_get(&compare->parent);
    App *app = parent ? g_object_get_data(G_OBJECT(parent), "tio-gui") : NULL;
    if (!app || !gtk_widget_get_visible(GTK_WIDGET(parent))) return G_SOURCE_CONTINUE;
    const char *filter = gtk_editable_get_text(GTK_EDITABLE(compare->filter));
    gboolean filter_changed = g_strcmp0(compare->last_filter, filter) != 0;
    if (filter_changed) { g_free(compare->last_filter); compare->last_filter = g_strdup(filter); }
    for (guint side = 0; side < 2; ++side) {
        guint selection = gtk_drop_down_get_selected(compare->sessions[side]);
        TioTab *tab = NULL;
        if (selection < compare->ids->len) {
            guint64 id = g_array_index(compare->ids, guint64, selection);
            for (guint i = 0; i < app->tabs->len; ++i) {
                TioTab *candidate = g_ptr_array_index(app->tabs, i);
                if (candidate->id == id) { tab = candidate; break; }
            }
        }
        guint64 rev = tab ? tio_log_model_revision(tab->log_model) : G_MAXUINT64 - 1;
        if (!filter_changed && compare->selected[side] == selection && compare->revisions[side] == rev) continue;
        compare->selected[side] = selection; compare->revisions[side] = rev;
        g_autofree gchar *text = tab ? tio_log_model_comparison(tab->log_model, filter)
            : g_strdup(_("Session closed. Reopen comparison to choose new sessions."));
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(compare->views[side]), text, -1);
        tio_ui_scroll_text_to_bottom(compare->views[side], NULL);
    }
    return G_SOURCE_CONTINUE;
}

static void compare_free(gpointer data)
{
    SessionCompare *compare = data;
    if (compare->timer) g_source_remove(compare->timer);
    g_weak_ref_clear(&compare->parent); g_array_unref(compare->ids); g_free(compare->last_filter); g_free(compare);
}

static void on_compare_sessions(GtkButton *button, gpointer data)
{
    (void)button; App *app = data;
    SessionCompare *compare = g_new0(SessionCompare, 1);
    compare->selected[0] = compare->selected[1] = G_MAXUINT;
    compare->revisions[0] = compare->revisions[1] = G_MAXUINT64;
    g_weak_ref_init(&compare->parent, app->window);
    compare->ids = g_array_new(FALSE, FALSE, sizeof(guint64));
    GtkStringList *names = gtk_string_list_new(NULL);
    for (guint i = 0; i < app->tabs->len; ++i) {
        TioTab *tab = g_ptr_array_index(app->tabs, i);
        g_array_append_val(compare->ids, tab->id);
        gtk_string_list_append(names, gtk_label_get_text(tab->title));
    }
    GtkWidget *window = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(window), _("Compare sessions"));
    gtk_window_set_transient_for(GTK_WINDOW(window), GTK_WINDOW(app->window));
    gtk_window_set_destroy_with_parent(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), 1100, 650);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_top(root, 12); gtk_widget_set_margin_bottom(root, 12);
    gtk_widget_set_margin_start(root, 12); gtk_widget_set_margin_end(root, 12);
    GtkWidget *hint = gtk_label_new(_("Read-only raw log comparison · latest 200 entries per session"));
    tio_dialog_wrap(GTK_LABEL(hint));
    gtk_box_append(GTK_BOX(root), hint);
    GtkWidget *bar = tio_adaptive_wrap_box_new(6);
    compare->follow = GTK_CHECK_BUTTON(gtk_check_button_new_with_label(_("Follow")));
    gtk_check_button_set_active(compare->follow, TRUE);
    compare->filter = GTK_ENTRY(gtk_entry_new());
    GtkWidget *caption = gtk_label_new(_("Shared substring filter"));
    tio_adaptive_label_configure(GTK_LABEL(caption));
    gtk_label_set_mnemonic_widget(GTK_LABEL(caption), GTK_WIDGET(compare->filter));
    gtk_widget_set_hexpand(GTK_WIDGET(compare->filter), TRUE);
    gtk_box_append(GTK_BOX(bar), GTK_WIDGET(compare->follow));
    gtk_box_append(GTK_BOX(bar), caption);
    gtk_box_append(GTK_BOX(bar), GTK_WIDGET(compare->filter));
    gtk_box_append(GTK_BOX(root), bar);
    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    compare->paned = GTK_PANED(paned);
    gtk_widget_set_vexpand(paned, TRUE);
    for (guint side = 0; side < 2; ++side) {
        GtkWidget *column = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        compare->sessions[side] = GTK_DROP_DOWN(gtk_drop_down_new(G_LIST_MODEL(g_object_ref(names)), NULL));
        tio_adaptive_dropdown_configure(compare->sessions[side], TRUE);
        gtk_drop_down_set_selected(compare->sessions[side], MIN(side, app->tabs->len ? app->tabs->len - 1 : 0));
        gtk_box_append(GTK_BOX(column), GTK_WIDGET(compare->sessions[side]));
        compare->views[side] = GTK_TEXT_VIEW(gtk_text_view_new());
        gtk_text_view_set_editable(compare->views[side], FALSE);
        gtk_text_view_set_monospace(compare->views[side], TRUE);
        GtkWidget *scroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
        gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 650);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(compare->views[side]));
        gtk_widget_set_vexpand(scroll, TRUE);
        gtk_widget_set_hexpand(scroll, TRUE);
        gtk_widget_set_size_request(scroll, 120, 120);
        gtk_box_append(GTK_BOX(column), scroll);
        if (!side) gtk_paned_set_start_child(GTK_PANED(paned), column);
        else gtk_paned_set_end_child(GTK_PANED(paned), column);
    }
    g_object_unref(names);
    gtk_box_append(GTK_BOX(root), paned);
    gtk_window_set_child(GTK_WINDOW(window), root);
    g_object_set_data_full(G_OBJECT(window), "session-compare", compare, compare_free);
    compare->timer = g_timeout_add(250, compare_refresh, compare);
    compare_refresh(compare);
    tio_adaptive_window_clamp_min(GTK_WINDOW(window));
    gtk_window_present(GTK_WINDOW(window));
}

GtkWidget *tio_native_console_tools_menu(App *app)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2); tio_ui_margins(box, 6);
    struct { const char *label; GCallback callback; } items[] = {
        {_("Compare sessions…"), G_CALLBACK(on_compare_sessions)},
        {_("Open recording / replay…"), G_CALLBACK(replay_clicked)},
        {_("Custom highlight rules…"), G_CALLBACK(on_highlight_rules)},
    };
    for (guint i = 0; i < G_N_ELEMENTS(items); i++) {
        GtkWidget *b = tio_native_console_button(box, items[i].label, items[i].callback, app);
        gtk_widget_add_css_class(b, "flat"); gtk_widget_add_css_class(b, "menu-item");
        gtk_label_set_xalign(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(b))), 0);
    }
    gtk_box_append(GTK_BOX(box), tio_release_ui_menu_button(app->window));
    return box;
}
