/* SPDX-License-Identifier: GPL-3.0-only */
#include "command_deck_private.h"
#include "quick_preset_io.h"
#include "payload.h"
#include "serial_composer.h"
#include "native_i18n.h"
#include <string.h>
#include "native_ui_wait.h"
static void settle(void);
static guint saved, loaded, sent;
static gboolean fail_save;
static GtkWidget *label_text(GtkWidget *root, const char *text);
static gboolean save(gpointer data, GError **error)
{
    (void)data; ++saved;
    if (fail_save) g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "test save failed");
    return !fail_save;
}
static gboolean send(const TioQuickCommand *c, gpointer data, GError **error)
{ (void)data; (void)error; ++sent; g_assert_cmpstr(c->payload, ==, "01 02"); return TRUE; }
static void load(GtkWidget *page, const char *payload, guint mode, guint ending, guint crc)
{
    (void)page; ++loaded;
    g_assert_cmpstr(payload, ==, "01 02"); g_assert_cmpuint(mode, ==, 1);
    g_assert_cmpuint(ending, ==, 3); g_assert_cmpuint(crc, ==, 2);
}
static const char *translate(const char *id)
{ return !strcmp(id, "Enter") || !strcmp(id, "Default") ? "WRONG TRANSLATION" : id; }
/* Exercise the production traversal with deterministic catalog callbacks so
 * user text matching a msgid is tested independently of the host's locale. */
static const char *test_retranslate(const char **id, const char *value)
{ return translate(*id ? *id : value); }
#define native_retranslate test_retranslate
#define native_translate translate
#include "native_widget_i18n.h"
#undef native_retranslate
#undef native_translate
static GtkWidget *find(GtkWidget *root, const char *action)
{
    const char *op = g_object_get_data(G_OBJECT(root), "action");
    if (op && !strcmp(op, action)) return root;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *result = find(c, action); if (result) return result;
    }
    return NULL;
}
static void click(GtkWidget *deck, const char *action)
{
    GtkWidget *button = find(deck, action); g_assert_nonnull(button); g_signal_emit_by_name(button, "clicked");
    if (gtk_widget_get_mapped(deck)) settle();
}
static GtkWidget *key(TioDeck *d, guint index)
{
    GtkWidget *child = gtk_widget_get_first_child(d->keys);
    while (child && index--) child = gtk_widget_get_next_sibling(child);
    g_assert_nonnull(child); return child;
}
/* Check allocations of the actual macro buttons, not GtkBox's orientation
 * property: the bottom box uses a custom height-for-width layout manager. */
static graphene_rect_t key_bounds(TioDeck *d, guint index)
{
    graphene_rect_t bounds;
    g_assert_true(gtk_widget_get_mapped(key(d, index)));
    g_assert_true(gtk_widget_compute_bounds(key(d, index), d->keys, &bounds));
    g_assert_cmpfloat(bounds.size.width, >, 0);
    g_assert_cmpfloat(bounds.size.height, >, 0);
    g_assert_cmpfloat(bounds.origin.x, >=, 0);
    g_assert_cmpfloat(bounds.origin.y, >=, 0);
    g_assert_cmpfloat(bounds.origin.x + bounds.size.width, <=, gtk_widget_get_width(d->keys));
    g_assert_cmpfloat(bounds.origin.y + bounds.size.height, <=, gtk_widget_get_height(d->keys));
    return bounds;
}
static void allocated_keys(TioDeck *d, guint count, gboolean column, gboolean require_wrap)
{
    settle();
    graphene_rect_t previous = key_bounds(d, 0);
    gboolean across = FALSE, wrapped = FALSE;
    for (guint i = 1; i < count; ++i) {
        graphene_rect_t bounds = key_bounds(d, i);
        if (column) {
            g_assert_cmpfloat(bounds.origin.x, ==, previous.origin.x);
            g_assert_cmpfloat(bounds.size.width, ==, previous.size.width);
            g_assert_cmpfloat(bounds.origin.y, >=, previous.origin.y + previous.size.height);
        } else if (bounds.origin.y == previous.origin.y) {
            across = TRUE;
            g_assert_cmpfloat(bounds.origin.x, >=, previous.origin.x + previous.size.width);
        } else {
            wrapped = TRUE;
            g_assert_cmpfloat(bounds.origin.y, >=, previous.origin.y + previous.size.height);
        }
        previous = bounds;
    }
    if (!column) { g_assert_true(across); if (require_wrap) g_assert_true(wrapped); }
    g_assert_cmpint(gtk_scrolled_window_get_min_content_height(GTK_SCROLLED_WINDOW(d->scroll)), >, 0);
    GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(d->scroll));
    graphene_rect_t first = key_bounds(d, 0);
    g_assert_cmpfloat(gtk_adjustment_get_page_size(a), >=, first.size.height);
    GtkAdjustment *h = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(d->scroll));
    g_assert_cmpfloat(gtk_adjustment_get_upper(h), <=, gtk_adjustment_get_page_size(h));
}
static void dock_allocations(TioDeck *d, gboolean right)
{
    graphene_rect_t group, scroll, controls;
    g_assert_true(gtk_widget_compute_bounds(d->group, d->root, &group));
    g_assert_true(gtk_widget_compute_bounds(d->scroll, d->root, &scroll));
    g_assert_true(gtk_widget_compute_bounds(d->controls, d->root, &controls));
    if (right) {
        g_assert_cmpfloat(group.origin.y + group.size.height, <=, scroll.origin.y);
        g_assert_cmpfloat(scroll.origin.y + scroll.size.height, <=, controls.origin.y);
    } else {
        g_assert_cmpfloat(group.origin.x + group.size.width, <=, scroll.origin.x);
        g_assert_cmpfloat(scroll.origin.x + scroll.size.width, <=, controls.origin.x);
    }
    g_assert_cmpfloat(controls.origin.x + controls.size.width, <=, gtk_widget_get_width(d->root));
    g_assert_cmpfloat(controls.origin.y + controls.size.height, <=, gtk_widget_get_height(d->root));
}
static void last_key_reachable(TioDeck *d, guint index)
{
    GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(d->scroll));
    g_assert_cmpfloat(gtk_adjustment_get_upper(a), >, gtk_adjustment_get_page_size(a));
    gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a));
    settle();
    g_assert_cmpfloat(gtk_adjustment_get_value(a), >, 0);
    graphene_rect_t bounds;
    g_assert_true(gtk_widget_compute_bounds(key(d, index), d->scroll, &bounds));
    g_assert_cmpfloat(bounds.origin.x, >=, 0);
    g_assert_cmpfloat(bounds.origin.y, >=, 0);
    g_assert_cmpfloat(bounds.origin.x + bounds.size.width, <=, gtk_widget_get_width(d->scroll));
    g_assert_cmpfloat(bounds.origin.y + bounds.size.height, <=, gtk_widget_get_height(d->scroll));
    gtk_adjustment_set_value(a, 0); settle();
}
static void context(TioDeck *d, guint index)
{
    if (gtk_widget_get_mapped(d->root)) settle();
    GtkWidget *b = key(d, index);
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(b);
    gboolean found = FALSE;
    for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        g_autoptr(GObject) c = g_list_model_get_item(controllers, i);
        if (GTK_IS_GESTURE_CLICK(c) && gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(c)) == GDK_BUTTON_SECONDARY) {
            g_signal_emit_by_name(c, "pressed", 1, 2.0, 2.0); found = TRUE;
        }
    }
    g_assert_true(found); g_assert_cmpuint(d->selected, ==, index);
    g_assert_cmpint(gtk_widget_get_visible(d->context), ==, gtk_widget_get_mapped(d->root));
}
static void fill(TioDeck *d)
{
    gtk_editable_set_text(GTK_EDITABLE(d->label), "Fifth");
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->payload)), "01 02", -1);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->mode), 1);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->ending), 3);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->crc), 2);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->color), 3);
}
static void editor(void)
{
    saved = loaded = sent = 0; fail_save = FALSE;
    if (!gtk_init_check()) { g_test_skip("GTK display unavailable"); return; }
    if (!g_list_model_get_n_items(gdk_display_get_monitors(gdk_display_get_default()))) {
        g_test_skip("No usable display monitor in this sandbox"); return;
    }
    TioSessionConfig config; tio_session_config_init(&config);
    GtkWidget *window = gtk_window_new(); g_object_ref_sink(window);
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_default_size(GTK_WINDOW(window), 680, 480);
    gtk_window_set_child(GTK_WINDOW(window), page);
    GtkWidget *middle = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *console = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(console, TRUE); gtk_widget_set_vexpand(console, TRUE);
    gtk_box_append(GTK_BOX(middle), console); gtk_box_append(GTK_BOX(middle), side);
    gtk_box_append(GTK_BOX(page), middle); gtk_box_append(GTK_BOX(page), bottom);
    TioCommandDeckCallbacks cb = {.send=send, .load=load, .save=save, .translate=translate};
    GtkWidget *deck = tio_command_deck_new(page, &config, &cb, NULL);
    tio_command_deck_mount(deck, bottom, side);
    gtk_window_present(GTK_WINDOW(window));
    wait_window_drawn(GTK_WINDOW(window));
    TioDeck *d = g_object_get_data(G_OBJECT(deck), "tio-deck");
    g_assert_true(gtk_widget_get_parent(deck) == bottom);
    g_assert_false(gtk_widget_get_visible(side));
    g_assert_false(gtk_widget_get_visible(d->editor));
    g_assert_cmpstr(((TioQuickGroup *)config.quick_groups->pdata[0])->name, ==, "Default");
    native_translate_widgets(deck);
    g_assert_cmpstr(gtk_string_list_get_string(GTK_STRING_LIST(gtk_drop_down_get_model(GTK_DROP_DOWN(d->group))), 0), ==, "Default");
    g_assert_nonnull(label_text(d->group, "Default"));
    GtkWidget *enterlabel = gtk_widget_get_first_child(gtk_button_get_child(GTK_BUTTON(key(d, 1))));
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(enterlabel)), ==, "Enter");
    /* '+' activates the actual in-place popover, with no persistent editor. */
    gtk_menu_button_popup(GTK_MENU_BUTTON(d->add)); settle(); fill(d); click(deck, "save");
    g_assert_cmpuint(saved, ==, 1);
    TioQuickGroup *g = config.quick_groups->pdata[0]; g_assert_cmpuint(g->commands->len, ==, 5);
    g_assert_cmpuint(((TioQuickCommand *)g->commands->pdata[4])->color, ==, 3);
    g_signal_emit_by_name(key(d, 4), "clicked"); g_assert_cmpuint(sent, ==, 1);
    context(d, 4); click(deck, "send"); g_assert_cmpuint(sent, ==, 2);
    context(d, 4); click(deck, "load"); g_assert_cmpuint(loaded, ==, 1);
    context(d, 4); click(deck, "duplicate");
    g = config.quick_groups->pdata[0]; g_assert_cmpuint(g->commands->len, ==, 6);
    g_assert_true(g->commands->pdata[4] != g->commands->pdata[5]);
    context(d, 5); click(deck, "edit");
    gtk_editable_set_text(GTK_EDITABLE(d->label), "Edited"); click(deck, "save");
    g_assert_cmpstr(((TioQuickCommand *)g->commands->pdata[5])->label, ==, "Edited");
    context(d, 5); click(deck, "up");
    g_assert_cmpstr(((TioQuickCommand *)g->commands->pdata[4])->label, ==, "Edited");
    context(d, 4); click(deck, "down");
    g_assert_cmpstr(((TioQuickCommand *)g->commands->pdata[5])->label, ==, "Edited");
    context(d, 5); click(deck, "edit");
    gtk_editable_set_text(GTK_EDITABLE(d->label), "Cancelled"); click(deck, "cancel");
    g_assert_cmpstr(((TioQuickCommand *)g->commands->pdata[5])->label, ==, "Edited");
    fail_save = TRUE; context(d, 5); click(deck, "delete");
    g = config.quick_groups->pdata[0]; g_assert_cmpuint(g->commands->len, ==, 6);
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(d->status)), ==, "test save failed"); fail_save = FALSE;
    context(d, 5); click(deck, "delete"); g = config.quick_groups->pdata[0];
    g_assert_cmpuint(g->commands->len, ==, 5);
    gtk_editable_set_text(GTK_EDITABLE(d->name), "New group"); click(deck, "group-add");
    g_assert_cmpuint(config.quick_groups->len, ==, 2);
    g_assert_cmpuint(gtk_drop_down_get_selected(GTK_DROP_DOWN(d->group)), ==, 1);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->group), 0);
    context(d, 4); click(deck, "edit");
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->group), 1);
    g_assert_false(d->editing); click(deck, "save");
    g_assert_cmpuint(((TioQuickGroup *)config.quick_groups->pdata[1])->commands->len, ==, 0);
    fail_save = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(d->name), "Failed group"); click(deck, "group-add");
    g_assert_cmpuint(config.quick_groups->len, ==, 2);
    g_assert_cmpuint(gtk_drop_down_get_selected(GTK_DROP_DOWN(d->group)), ==, 1);
    fail_save = FALSE;
    gtk_editable_set_text(GTK_EDITABLE(d->name), "Renamed"); click(deck, "group-rename");
    g_assert_cmpstr(((TioQuickGroup *)config.quick_groups->pdata[1])->name, ==, "Renamed");
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->group), 0);
    click(deck, "dock");
    g_assert_true(gtk_widget_get_parent(deck) == side); g_assert_true(gtk_widget_get_visible(side));
    wait_window_drawn(GTK_WINDOW(window));
    allocated_keys(d, 5, TRUE, FALSE); dock_allocations(d, TRUE);
    GtkPolicyType h, v; gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(d->scroll), &h, &v);
    g_assert_cmpint(h, ==, GTK_POLICY_NEVER); g_assert_cmpint(v, ==, GTK_POLICY_AUTOMATIC);
    context(d, 4); click(deck, "edit");
    g_autoptr(GCancellable) cancel = tio_quick_request_begin(G_OBJECT(deck));
    click(deck, "collapse");
    g_assert_false(d->editing); g_assert_true(g_cancellable_is_cancelled(cancel));
    g_assert_false(gtk_widget_get_visible(side)); g_assert_true(gtk_widget_get_visible(d->anchor));
    g_signal_emit_by_name(d->anchor, "clicked"); g_assert_true(gtk_widget_get_visible(side));
    click(deck, "dock"); g_assert_true(gtk_widget_get_parent(deck) == bottom);
    g_assert_cmpuint(gtk_drop_down_get_selected(GTK_DROP_DOWN(d->group)), ==, 0);
    gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(d->scroll), &h, &v);
    g_assert_cmpint(h, ==, GTK_POLICY_NEVER); g_assert_cmpint(v, ==, GTK_POLICY_AUTOMATIC);
    settle(); allocated_keys(d, 5, FALSE, FALSE); dock_allocations(d, FALSE);
    /* The fallback handle restores both dock modes without losing callbacks. */
    context(d, 4); click(deck, "edit");
    g_autoptr(GCancellable) bottom_cancel = tio_quick_request_begin(G_OBJECT(deck));
    click(deck, "collapse");
    g_assert_false(gtk_widget_get_visible(deck)); g_assert_false(d->editing);
    g_assert_true(g_cancellable_is_cancelled(bottom_cancel));
    g_assert_true(gtk_widget_get_visible(d->anchor));
    g_signal_emit_by_name(d->anchor, "clicked"); settle();
    g_assert_true(gtk_widget_get_mapped(deck)); allocated_keys(d, 5, FALSE, FALSE);
    g_signal_emit_by_name(key(d, 4), "clicked"); g_assert_cmpuint(sent, ==, 3);
    context(d, 4); click(deck, "load"); g_assert_cmpuint(loaded, ==, 2);
    click(deck, "dock"); allocated_keys(d, 5, TRUE, FALSE);
    g_signal_emit_by_name(key(d, 4), "clicked"); g_assert_cmpuint(sent, ==, 4);
    context(d, 4); click(deck, "load"); g_assert_cmpuint(loaded, ==, 3);
    tio_command_deck_page_shutdown(page);
    g_signal_emit_by_name(key(d, 4), "clicked"); g_assert_cmpuint(sent, ==, 4);
    click(deck, "load"); g_assert_cmpuint(loaded, ==, 3);
    gtk_window_destroy(GTK_WINDOW(window)); g_object_unref(window); tio_session_config_clear(&config);
}
static void structure(void)
{
    saved = loaded = sent = 0; fail_save = FALSE;
    if (!gtk_init_check()) { g_test_skip("GTK unavailable"); return; }
    TioSessionConfig config; tio_session_config_init(&config);
    TioQuickGroup *g = tio_quick_groups_ensure(&config)->pdata[0];
    for (guint i = 4; i < 24; ++i) {
        TioQuickCommand c = {"Extra", "01 02", 1, 3, 2, 0, 1, 0};
        g_assert_true(tio_quick_command_set(g, i, &c, NULL));
    }
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0); g_object_ref_sink(page);
    GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(page), side); gtk_box_append(GTK_BOX(page), bottom);
    TioCommandDeckCallbacks cb = {.send=send, .load=load, .save=save, .translate=translate};
    GtkWidget *deck = tio_command_deck_new(page, &config, &cb, NULL);
    tio_command_deck_mount(deck, bottom, side);
    TioDeck *d = g_object_get_data(G_OBJECT(deck), "tio-deck");
    guint count = 0;
    for (GtkWidget *k = gtk_widget_get_first_child(d->keys); k; k = gtk_widget_get_next_sibling(k)) {
        g_assert_true(GTK_IS_BUTTON(k)); g_assert_true(gtk_widget_has_css_class(k, "tio-macro-key"));
        g_assert_nonnull(g_object_get_data(G_OBJECT(k), "user-content")); ++count;
    }
    g_assert_cmpuint(count, ==, 24);
    g_assert_false(gtk_widget_get_visible(d->editor)); g_assert_false(gtk_widget_get_visible(d->manage));
    int height; gtk_widget_measure(deck, GTK_ORIENTATION_VERTICAL, -1, &height, NULL, NULL, NULL);
    g_assert_cmpint(height, <=, 80);
    g_signal_emit_by_name(key(d, 4), "clicked");
    context(d, 4); click(deck, "load");
    context(d, 4); click(deck, "send");
    context(d, 4); click(deck, "duplicate");
    g_assert_cmpuint(g->commands->len, ==, 25);
    context(d, 24); click(deck, "edit"); fill(d); click(deck, "save");
    g_assert_cmpstr(((TioQuickCommand *)g->commands->pdata[24])->label, ==, "Fifth");
    context(d, 24); click(deck, "up");
    g_assert_cmpstr(((TioQuickCommand *)g->commands->pdata[23])->label, ==, "Fifth");
    context(d, 23); click(deck, "down");
    fail_save = TRUE; context(d, 24); click(deck, "delete"); fail_save = FALSE;
    g = config.quick_groups->pdata[0]; g_assert_cmpuint(g->commands->len, ==, 25);
    context(d, 24); click(deck, "delete"); g = config.quick_groups->pdata[0];
    g_assert_cmpuint(g->commands->len, ==, 24);
    context(d, 4); click(deck, "edit");
    gtk_editable_set_text(GTK_EDITABLE(d->label), "Cancelled"); click(deck, "cancel");
    g_assert_cmpstr(((TioQuickCommand *)g->commands->pdata[4])->label, ==, "Extra");
    context(d, 4); click(deck, "edit");
    tio_quick_group_add(config.quick_groups, "Other", NULL); tio_command_deck_refresh(deck);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->group), 1);
    g_assert_false(d->editing); click(deck, "save");
    g_assert_cmpuint(((TioQuickGroup *)config.quick_groups->pdata[1])->commands->len, ==, 0);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->group), 0);
    click(deck, "dock"); g_assert_true(gtk_widget_get_parent(deck) == side);
    click(deck, "collapse"); g_assert_false(gtk_widget_get_visible(side));
    g_signal_emit_by_name(d->anchor, "clicked"); g_assert_true(gtk_widget_get_visible(side));
    click(deck, "dock"); g_assert_true(gtk_widget_get_parent(deck) == bottom);
    /* An imported candidate rolls back without touching independent snapshots. */
    g_autoptr(GPtrArray) copy = tio_quick_groups_copy(config.quick_groups);
    GPtrArray *old = config.quick_groups, *parsed = NULL;
    const char *json = "{\"version\":1,\"groups\":[{\"name\":\"Imported\",\"commands\":[]}]}";
    g_assert_true(tio_quick_groups_decode(&parsed, json, strlen(json), NULL));
    config.quick_groups = parsed; fail_save = TRUE;
    g_assert_false(tio_deck_commit(d, old)); fail_save = FALSE;
    g_assert_true(config.quick_groups == old);
    g_assert_cmpstr(((TioQuickGroup *)copy->pdata[0])->name, ==, "Default");
    g_assert_cmpuint(((TioQuickGroup *)copy->pdata[0])->commands->len, ==, 24);
    tio_command_deck_page_shutdown(page); g_object_unref(page); tio_session_config_clear(&config);
}
static void settle(void)
{
    gint64 until = g_get_monotonic_time() + 120000;
    do { while (g_main_context_iteration(NULL, FALSE)) {} g_usleep(1000); }
    while (g_get_monotonic_time() < until);
}
static GtkWidget *label_text(GtkWidget *root, const char *text)
{
    if (GTK_IS_LABEL(root) && !strcmp(gtk_label_get_text(GTK_LABEL(root)), text)) return root;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *result = label_text(c, text); if (result) return result;
    }
    return NULL;
}
static void full_label(GtkWidget *label)
{
    g_assert_true(GTK_IS_LABEL(label));
    g_assert_cmpint(gtk_label_get_ellipsize(GTK_LABEL(label)), ==, PANGO_ELLIPSIZE_NONE);
    PangoLayout *layout = gtk_label_get_layout(GTK_LABEL(label));
    g_assert_false(pango_layout_is_ellipsized(layout));
    int width, height; pango_layout_get_pixel_size(layout, &width, &height);
    g_assert_cmpint(gtk_widget_get_width(label), >=, width);
    g_assert_cmpint(gtk_widget_get_height(label), >=, height);
}
static void text_tail_reachable(GtkWidget *scroll, GtkWidget *label)
{
    GtkAdjustment *a = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll));
    g_assert_cmpfloat(gtk_adjustment_get_upper(a), >, gtk_adjustment_get_page_size(a));
    gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a));
    settle();
    g_assert_cmpfloat(gtk_adjustment_get_value(a), >, 0);
    graphene_rect_t bounds;
    g_assert_true(gtk_widget_compute_bounds(label, scroll, &bounds));
    g_assert_cmpfloat(bounds.origin.x + bounds.size.width, >, 0);
    g_assert_cmpfloat(bounds.origin.x + bounds.size.width, <=, gtk_widget_get_width(scroll));
}
static void group_scroll(GtkWidget *root, const char *name, guint *count)
{
    if (GTK_IS_SCROLLED_WINDOW(root) && g_object_get_data(G_OBJECT(root), "user-content")) {
        GtkWidget *label = label_text(root, name);
        if (label && gtk_widget_get_mapped(label)) {
            ++*count; full_label(label);
            g_assert_cmpint(gtk_widget_get_width(root), <=, 180);
            text_tail_reachable(root, label);
        }
    }
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) group_scroll(c, name, count);
}
static void real_layout(void)
{
    fail_save = FALSE;
    if (!gtk_init_check()) { g_test_skip("GTK unavailable"); return; }
    if (!g_list_model_get_n_items(gdk_display_get_monitors(gdk_display_get_default()))) {
        g_test_skip("No usable monitor"); return;
    }
    const guint macro_count = 64;
    const int widths[] = {1440, 960, 960, 680}, heights[] = {700, 480, 220, 480};
    g_autofree char *word = g_strnfill(4096, 'W');
    g_autofree char *long_name = g_strconcat("Default 串口測試🚀 ", word, " multiple words full name", NULL);
    g_autofree char *other_name = g_strconcat("Other 使用者群組 ", word, " last characters", NULL);
    for (guint n = 0; n < G_N_ELEMENTS(widths); ++n) {
        TioSessionConfig config; tio_session_config_init(&config);
        TioQuickGroup *g = tio_quick_groups_ensure(&config)->pdata[0];
        g_assert_true(tio_quick_group_rename(config.quick_groups, 0, long_name, NULL));
        g_assert_nonnull(tio_quick_group_add(config.quick_groups, other_name, NULL));
        TioQuickCommand c = {long_name, "AB", 2, 0, 0, 0, 0, 0};
        g_assert_true(tio_quick_command_set(g, 0, &c, NULL));
        c.label = "GPIO status query";
        g_assert_true(tio_quick_command_set(g, 2, &c, NULL));
        for (guint i = 4; i < macro_count; ++i) g_assert_true(tio_quick_command_set(g, i, &c, NULL));
        const char *multiword = "Read the transceiver diagnostic register and clear latched status";
        c.label = (gchar *)multiword; g_assert_true(tio_quick_command_set(g, 3, &c, NULL));
        g_assert_cmpuint(g->commands->len, ==, macro_count);
        GtkWidget *window = gtk_window_new(); g_object_ref_sink(window);
        GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        GtkWidget *middle = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        GtkWidget *console = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        GtkWidget *side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_hexpand(console, TRUE); gtk_widget_set_vexpand(middle, TRUE);
        gtk_box_append(GTK_BOX(middle), console); gtk_box_append(GTK_BOX(middle), side);
        gtk_box_append(GTK_BOX(page), middle); gtk_box_append(GTK_BOX(page), bottom);
        TioCommandDeckCallbacks cb = {.save=save, .translate=translate};
        GtkWidget *deck = tio_command_deck_new(page, &config, &cb, NULL);
        tio_command_deck_mount(deck, bottom, side);
        TioDeck *d = g_object_get_data(G_OBJECT(deck), "tio-deck");
        /* Initial selection must use the populated first group, not the empty
         * last group when the dropdown starts at GTK_INVALID_LIST_POSITION. */
        g_assert_cmpuint(gtk_drop_down_get_selected(GTK_DROP_DOWN(d->group)), ==, 0);
        guint key_count = 0;
        for (GtkWidget *child = gtk_widget_get_first_child(d->keys); child;
             child = gtk_widget_get_next_sibling(child)) ++key_count;
        g_assert_cmpuint(key_count, ==, macro_count);
        /* Match the workspace's Commands toggle/property binding. The editor
         * test separately exercises the standalone collapse/reopen handle. */
        GtkWidget *commands = g_object_ref_sink(gtk_toggle_button_new());
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(commands), TRUE);
        g_object_set_data(G_OBJECT(bottom), "tio-commands-toggle", commands);
        g_object_bind_property(commands, "active", bottom, "visible", G_BINDING_SYNC_CREATE);
        gtk_window_set_default_size(GTK_WINDOW(window), widths[n], heights[n]);
        gtk_window_set_child(GTK_WINDOW(window), page); gtk_window_present(GTK_WINDOW(window)); settle();
        g_assert_cmpint(gtk_widget_get_width(window), <=, widths[n]);
        GtkWidget *label = label_text(key(d, 0), long_name); full_label(label);
        full_label(label_text(key(d, 1), "Enter"));
        full_label(label_text(key(d, 2), "GPIO status query"));
        g_assert_cmpint(gtk_widget_get_width(key(d, 0)), <=, gtk_widget_get_width(d->scroll));
        allocated_keys(d, macro_count, FALSE, TRUE); dock_allocations(d, FALSE);
        last_key_reachable(d, macro_count - 1);
        GtkWidget *caption_scroll = gtk_widget_get_ancestor(label, GTK_TYPE_SCROLLED_WINDOW);
        g_assert_nonnull(caption_scroll); g_assert_true(caption_scroll != d->scroll);
        text_tail_reachable(caption_scroll, label);
        context(d, 0); click(deck, "edit");
        g_autoptr(GCancellable) bottom_cancel = tio_quick_request_begin(G_OBJECT(deck));
        click(deck, "collapse");
        g_assert_false(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(commands)));
        g_assert_false(gtk_widget_get_visible(bottom)); g_assert_false(gtk_widget_get_mapped(deck));
        g_assert_false(d->editing); g_assert_true(g_cancellable_is_cancelled(bottom_cancel));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(commands), TRUE); settle();
        g_assert_true(gtk_widget_get_mapped(deck)); allocated_keys(d, macro_count, FALSE, TRUE);
        graphene_rect_t bounds;
        g_assert_true(gtk_widget_compute_bounds(d->controls, window, &bounds));
        g_assert_cmpfloat(bounds.origin.x + bounds.size.width, <=, widths[n]);
        g_assert_cmpfloat(bounds.origin.y + bounds.size.height, <=, heights[n]);
        guint cells = 0; group_scroll(d->group, long_name, &cells); g_assert_cmpuint(cells, >, 0);
        guint selected_cells = cells;
        GtkWidget *toggle = gtk_widget_get_first_child(d->group);
        g_assert_true(GTK_IS_TOGGLE_BUTTON(toggle));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(toggle), TRUE); settle();
        cells = 0; group_scroll(d->group, long_name, &cells); g_assert_cmpuint(cells, >, selected_cells);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(toggle), FALSE); settle();
        gtk_drop_down_set_selected(GTK_DROP_DOWN(d->group), 1); settle();
        cells = 0; group_scroll(d->group, other_name, &cells); g_assert_cmpuint(cells, >, 0);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(d->group), 0); settle();
        cells = 0; group_scroll(d->group, long_name, &cells); g_assert_cmpuint(cells, >, 0);
        native_translate_widgets(deck);
        g_assert_cmpstr(gtk_string_list_get_string(GTK_STRING_LIST(gtk_drop_down_get_model(GTK_DROP_DOWN(d->group))), 0), ==, long_name);
        g_assert_cmpstr(gtk_string_list_get_string(GTK_STRING_LIST(gtk_drop_down_get_model(GTK_DROP_DOWN(d->group))), 1), ==, other_name);
        g_assert_nonnull(label_text(key(d, 1), "Enter"));
        click(deck, "dock"); settle();
        g_assert_cmpint(gtk_widget_get_width(side), <=, 260);
        label = label_text(key(d, 0), long_name); full_label(label);
        GtkWidget *legend_scroll = gtk_widget_get_ancestor(label, GTK_TYPE_SCROLLED_WINDOW);
        g_assert_nonnull(legend_scroll); g_assert_true(legend_scroll != d->scroll);
        text_tail_reachable(legend_scroll, label);
        label = label_text(key(d, 3), multiword); full_label(label);
        g_assert_true(gtk_label_get_wrap(GTK_LABEL(label)));
        g_assert_cmpint(gtk_label_get_wrap_mode(GTK_LABEL(label)), ==, PANGO_WRAP_WORD_CHAR);
        g_assert_cmpint(pango_layout_get_line_count(gtk_label_get_layout(GTK_LABEL(label))), >, 1);
        allocated_keys(d, macro_count, TRUE, FALSE); dock_allocations(d, TRUE);
        last_key_reachable(d, macro_count - 1);
        g_assert_true(gtk_widget_compute_bounds(d->controls, window, &bounds));
        g_assert_cmpfloat(bounds.origin.y + bounds.size.height, <=, heights[n]);
        g_assert_cmpint(gtk_widget_get_width(window), <=, widths[n]);
        g_assert_cmpint(gtk_widget_get_height(window), <=, heights[n]);
        context(d, 0); click(deck, "edit");
        g_autoptr(GCancellable) side_cancel = tio_quick_request_begin(G_OBJECT(deck));
        /* Direct toggle closure must cancel work too, without calling layout. */
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(commands), FALSE); settle();
        g_assert_false(gtk_widget_get_visible(side)); g_assert_false(gtk_widget_get_mapped(deck));
        g_assert_false(d->editing); g_assert_true(g_cancellable_is_cancelled(side_cancel));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(commands), TRUE); settle();
        g_assert_true(gtk_widget_get_mapped(deck)); allocated_keys(d, macro_count, TRUE, FALSE);
        click(deck, "collapse");
        g_assert_false(gtk_widget_get_visible(side));
        g_assert_false(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(commands)));
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(commands), TRUE); settle();
        g_assert_true(gtk_widget_get_visible(side));
        click(deck, "dock"); allocated_keys(d, macro_count, FALSE, TRUE); dock_allocations(d, FALSE);
        tio_command_deck_page_shutdown(page); gtk_window_destroy(GTK_WINDOW(window)); g_object_unref(window);
        g_object_unref(commands); tio_session_config_clear(&config);
    }
}
typedef struct { GtkWidget *page; GBytes *expected; guint sends; guint64 token; } CrcBackend;
static TioComposerReady crc_probe(gpointer data) { (void)data; return TIO_COMPOSER_READY; }
static gboolean crc_send(GBytes *bytes, guint64 token, gpointer data, GError **error)
{
    (void)error; CrcBackend *b = data;
    g_assert_true(g_bytes_equal(bytes, b->expected)); ++b->sends; b->token = token; return TRUE;
}
static void crc_load(GtkWidget *page, const char *payload, guint mode, guint ending, guint crc)
{ tio_composer_load(page, payload, mode, ending, crc); }
static gboolean crc_command(const TioQuickCommand *c, gpointer data, GError **error)
{
    CrcBackend *b = data;
    g_autoptr(GByteArray) bytes = c->mode == 2 ? tio_payload_build_literal(c->payload, c->ending, c->crc, error)
        : tio_payload_build(c->payload, c->mode == 1, c->ending, c->crc, error);
    g_assert_nonnull(bytes);
    gsize size; const void *expected = g_bytes_get_data(b->expected, &size);
    g_assert_cmpmem(bytes->data, bytes->len, expected, size); ++b->sends; return TRUE;
}
static void crc_composer(void)
{
    fail_save = FALSE;
    if (!gtk_init_check()) { g_test_skip("GTK unavailable"); return; }
    TioSessionConfig config; tio_session_config_init(&config);
    TioQuickGroup *g = tio_quick_groups_ensure(&config)->pdata[0];
    g_ptr_array_set_size(g->commands, 0);
    GtkWidget *page = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    GtkWidget *entry = gtk_entry_new(), *send_button = gtk_button_new();
    const char *endings[] = {"None", "LF", "CR", "CRLF", NULL};
    GtkWidget *ending = gtk_drop_down_new_from_strings(endings);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_append(GTK_BOX(page), row);
    gtk_box_append(GTK_BOX(row), entry); gtk_box_append(GTK_BOX(row), ending); gtk_box_append(GTK_BOX(row), send_button);
    CrcBackend b = {.page=page};
    TioComposerBackend backend = {.probe=crc_probe, .send=crc_send, .translate=translate, .user=&b};
    tio_composer_attach(page, page, GTK_ENTRY(entry), GTK_DROP_DOWN(ending), GTK_BUTTON(send_button), &backend);
    TioCommandDeckCallbacks cb = {.send=crc_command, .load=crc_load, .save=save, .translate=translate};
    GtkWidget *deck = tio_command_deck_new(page, &config, &cb, &b); gtk_box_append(GTK_BOX(page), deck);
    TioDeck *d = g_object_get_data(G_OBJECT(deck), "tio-deck");
    g_assert_cmpuint(g_list_model_get_n_items(gtk_drop_down_get_model(GTK_DROP_DOWN(d->crc))), ==, 6);
    for (guint mode = 0; mode < 3; ++mode)
        for (guint crc = 0; crc < 6; ++crc) {
            TioQuickCommand c = {"CRC", mode == 1 ? "31 32 33 34 35 36 37 38 39" : "123456789", mode, 3, crc, 0, 0, 0};
            g_assert_true(tio_quick_command_set(g, 0, &c, NULL)); tio_command_deck_refresh(deck);
            const guint8 checksums[][4] = {{0}, {0xf4}, {0x37, 0x4b}, {0x26, 0x39, 0xf4, 0xcb}, {0xdd}, {0x31}};
            const guint sizes[] = {0, 1, 2, 4, 1, 1};
            guint8 expected[15] = "123456789";
            memcpy(expected + 9, checksums[crc], sizes[crc]);
            expected[9 + sizes[crc]] = '\r'; expected[10 + sizes[crc]] = '\n';
            b.expected = g_bytes_new(expected, 11 + sizes[crc]);
            g_signal_emit_by_name(key(d, 0), "clicked");
            context(d, 0); click(deck, "edit");
            g_assert_cmpuint(gtk_drop_down_get_selected(GTK_DROP_DOWN(d->crc)), ==, crc);
            click(deck, "save");
            context(d, 0); click(deck, "load"); tio_composer_send(page);
            g_assert_cmpuint(b.sends, ==, (mode * 6 + crc + 1) * 2);
            tio_composer_complete(page, b.token, TRUE); g_clear_pointer(&b.expected, g_bytes_unref);
        }
    tio_composer_shutdown(page); tio_command_deck_page_shutdown(page); g_object_unref(page); tio_session_config_clear(&config);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL); g_test_add_func("/w6/groups/gtk-compact-structure", structure);
    g_test_add_func("/w6/groups/gtk-keycaps-popovers-dock", editor);
    g_test_add_func("/w6/groups/gtk-real-long-label-layout", real_layout);
    g_test_add_func("/w6/groups/gtk-all-crcs-command-composer", crc_composer);
    return g_test_run();
}
