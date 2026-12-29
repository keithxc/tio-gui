/* SPDX-License-Identifier: GPL-3.0-only */
#include "command_deck_private.h"
#include "quick_preset_io.h"
#include "ui_adaptive_controls.h"
#include "ui_wrap_layout.h"
#include <string.h>

const char *tio_deck_tr(TioDeck *d, const char *id)
{ return d->cb.translate ? d->cb.translate(id) : id; }
static TioQuickGroup *current(TioDeck *d)
{
    guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(d->group));
    return d->config && i < d->config->quick_groups->len ? d->config->quick_groups->pdata[i] : NULL;
}
static TioQuickCommand *selected(TioDeck *d)
{
    TioQuickGroup *g = current(d);
    return g && d->selected < g->commands->len ? g->commands->pdata[d->selected] : NULL;
}
void tio_deck_status(TioDeck *d, const char *text)
{
    gtk_label_set_text(GTK_LABEL(d->status), text && *text ? tio_deck_tr(d, text) : "");
    gtk_widget_set_visible(d->status, text && *text);
}
static void cancel_edit(TioDeck *d)
{
    d->editing = FALSE; d->selected = GTK_INVALID_LIST_POSITION;
    gtk_popover_popdown(GTK_POPOVER(d->editor));
    gtk_popover_popdown(GTK_POPOVER(d->context));
    gtk_popover_popdown(GTK_POPOVER(d->manage));
    tio_quick_request_cancel(G_OBJECT(d->root));
}
static void action(GtkButton *button, gpointer data);
static GtkWidget *button(TioDeck *d, GtkWidget *box, const char *label, const char *op)
{
    GtkWidget *b = gtk_button_new_with_label(tio_deck_tr(d, label));
    g_object_set_data(G_OBJECT(b), "i18n-label", (gpointer)label);
    g_object_set_data(G_OBJECT(b), "action", (gpointer)op);
    g_signal_connect(b, "clicked", G_CALLBACK(action), d);
    gtk_box_append(GTK_BOX(box), b); return b;
}
static void send_selected(TioDeck *d, gboolean load)
{
    TioQuickCommand *c = selected(d);
    g_autoptr(GError) error = NULL;
    if (!c) return;
    if (load && d->cb.load) d->cb.load(d->page, c->payload, c->mode, c->ending, c->crc);
    else if (!load && (!tio_quick_command_valid(c, &error) ||
             (d->cb.send && !d->cb.send(c, d->data, &error))))
        tio_deck_status(d, error ? error->message : tio_deck_tr(d, "Operation failed"));
}
static void key_clicked(GtkButton *b, gpointer data)
{
    TioDeck *d = data;
    if (!d->config) return;
    d->selected = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "index"));
    send_selected(d, FALSE);
}
static void secondary(GtkGestureClick *gesture, gint n, double x, double y, gpointer data)
{
    (void)n; TioDeck *d = data;
    if (!d->config) return;
    GtkWidget *key = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    d->selected = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(key), "index"));
    graphene_point_t point = GRAPHENE_POINT_INIT(x, y), target;
    if (gtk_widget_compute_point(key, d->root, &point, &target)) {
        GdkRectangle rect = {(int)target.x, (int)target.y, 1, 1};
        gtk_popover_set_pointing_to(GTK_POPOVER(d->context), &rect);
    }
    if (gtk_widget_get_mapped(d->root)) gtk_popover_popup(GTK_POPOVER(d->context));
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}
static void rows(TioDeck *d)
{
    cancel_edit(d);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(d->keys))) gtk_box_remove(GTK_BOX(d->keys), child);
    TioQuickGroup *g = current(d);
    gtk_editable_set_text(GTK_EDITABLE(d->name), g ? g->name : "");
    gtk_widget_set_sensitive(d->add, g != NULL);
    int row_height = 1;
    const char *colors[] = {NULL, "#f06936", "#38845b", "#387ab8", "#8661ae", "#c64545"};
    for (guint i = 0; g && i < g->commands->len; ++i) {
        TioQuickCommand *c = g->commands->pdata[i];
        GtkWidget *key = gtk_button_new(), *legend = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
        GtkWidget *label = gtk_label_new(c->label);
        g_object_set_data(G_OBJECT(label), "user-content", GINT_TO_POINTER(1));
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_NONE);
        gboolean scroll_legend = g_utf8_strlen(c->label, -1) > 96;
        gtk_label_set_wrap(GTK_LABEL(label), !scroll_legend);
        gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        if (!scroll_legend) gtk_label_set_max_width_chars(GTK_LABEL(label), d->right ? 18 : 23);
        gtk_widget_set_hexpand(label, d->right);
        if (c->color && c->color < G_N_ELEMENTS(colors)) {
            GtkWidget *badge = gtk_label_new(NULL);
            g_autofree gchar *markup = g_strdup_printf("<span foreground=\"%s\">●</span>", colors[c->color]);
            gtk_label_set_markup(GTK_LABEL(badge), markup); gtk_box_append(GTK_BOX(legend), badge);
        }
        if (scroll_legend) {
            /* A pathological imported label must also leave room for the terminal. */
            GtkWidget *scroll = gtk_scrolled_window_new();
            gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
            gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(scroll), d->right ? 140 : 180);
            gtk_scrolled_window_set_max_content_width(GTK_SCROLLED_WINDOW(scroll), d->right ? 140 : 180);
            gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), FALSE);
            gtk_widget_set_focusable(scroll, TRUE);
            int width;
            gtk_widget_measure(label, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &width, NULL, NULL);
            gtk_widget_set_size_request(label, width, -1);
            g_object_set_data(G_OBJECT(scroll), "user-content", GINT_TO_POINTER(1));
            gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), label);
            gtk_box_append(GTK_BOX(legend), scroll);
        } else gtk_box_append(GTK_BOX(legend), label);
        gtk_button_set_child(GTK_BUTTON(key), legend);
        g_object_set_data(G_OBJECT(key), "user-content", GINT_TO_POINTER(1));
        gtk_widget_add_css_class(key, "tio-macro-key");
        gtk_widget_set_tooltip_text(key, c->payload);
        g_object_set_data(G_OBJECT(key), "index", GUINT_TO_POINTER(i));
        g_signal_connect(key, "clicked", G_CALLBACK(key_clicked), d);
        GtkGesture *gesture = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), GDK_BUTTON_SECONDARY);
        g_signal_connect(gesture, "pressed", G_CALLBACK(secondary), d);
        gtk_widget_add_controller(key, GTK_EVENT_CONTROLLER(gesture));
        gtk_box_append(GTK_BOX(d->keys), key);
        int width, height;
        gtk_widget_measure(key, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &width, NULL, NULL);
        gtk_widget_measure(key, GTK_ORIENTATION_VERTICAL, width, NULL, &height, NULL, NULL);
        row_height = MAX(row_height, height);
    }
    /* An automatic vertical scroller otherwise has a zero content minimum.
     * Keep a complete key row visible while the remaining wrapped rows scroll. */
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(d->scroll), -1);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(d->scroll), row_height);
    if (!d->right)
        gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(d->scroll), MAX(160, row_height));
}
void tio_deck_rebuild(TioDeck *d)
{
    guint old = gtk_drop_down_get_selected(GTK_DROP_DOWN(d->group));
    GtkStringList *names = gtk_string_list_new(NULL);
    for (guint i = 0; i < d->config->quick_groups->len; ++i)
        gtk_string_list_append(names, ((TioQuickGroup *)d->config->quick_groups->pdata[i])->name);
    d->refreshing = TRUE;
    gtk_drop_down_set_model(GTK_DROP_DOWN(d->group), G_LIST_MODEL(names)); g_object_unref(names);
    /* A new dropdown has no selection. Start at the first group rather than
     * clamping GTK_INVALID_LIST_POSITION to the final (possibly empty) group. */
    if (d->config->quick_groups->len)
        gtk_drop_down_set_selected(GTK_DROP_DOWN(d->group), old == GTK_INVALID_LIST_POSITION
            ? 0 : MIN(old, d->config->quick_groups->len - 1));
    d->refreshing = FALSE; rows(d);
}
gboolean tio_deck_commit(TioDeck *d, GPtrArray *old)
{
    g_autoptr(GError) error = NULL;
    g_autofree gchar *check = tio_quick_groups_encode(d->config->quick_groups, &error);
    gboolean ok = check && (!d->cb.save || d->cb.save(d->data, &error));
    if (!ok) {
        g_ptr_array_unref(d->config->quick_groups); d->config->quick_groups = old;
    } else g_ptr_array_unref(old);
    tio_deck_rebuild(d);
    tio_deck_status(d, ok ? "" : error ? error->message : tio_deck_tr(d, "Operation failed"));
    return ok;
}
void tio_command_deck_refresh(GtkWidget *deck)
{
    TioDeck *d = g_object_get_data(G_OBJECT(deck), "tio-deck");
    if (d && d->config) { tio_quick_groups_ensure(d->config); tio_deck_rebuild(d); }
}
void tio_command_deck_shutdown(GtkWidget *deck)
{
    TioDeck *d = g_object_get_data(G_OBJECT(deck), "tio-deck");
    if (!d) return;
    cancel_edit(d); d->config = NULL; d->data = NULL;
    d->cb.send = NULL; d->cb.save = NULL; d->cb.load = NULL;
    gtk_widget_set_sensitive(deck, FALSE);
    if (d->anchor) gtk_widget_set_sensitive(d->anchor, FALSE);
}
static void group_changed(GObject *obj, GParamSpec *spec, gpointer data)
{ (void)obj; (void)spec; TioDeck *d = data; if (d->config && !d->refreshing) rows(d); }
static void editor_open(TioDeck *d, gboolean edit)
{
    TioQuickCommand empty = {.label="", .payload=""};
    TioQuickCommand *c = edit ? selected(d) : &empty;
    if (!current(d) || !c) return;
    d->edit_group = gtk_drop_down_get_selected(GTK_DROP_DOWN(d->group));
    d->edit_index = edit ? d->selected : GTK_INVALID_LIST_POSITION;
    d->editing = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(d->label), c->label);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->payload)), c->payload, -1);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->mode), c->mode);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->ending), c->ending);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->crc), c->crc);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(d->color), c->color);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(d->delay), c->delay);
    gtk_popover_popdown(GTK_POPOVER(d->context));
    if (gtk_widget_get_mapped(d->root)) gtk_popover_popup(GTK_POPOVER(d->editor));
}
static void editor_show(GObject *obj, GParamSpec *spec, gpointer data)
{
    (void)spec; TioDeck *d = data;
    if (gtk_widget_get_visible(GTK_WIDGET(obj)) && !d->editing) editor_open(d, FALSE);
    if (!gtk_widget_get_visible(GTK_WIDGET(obj))) d->editing = FALSE;
}
static void layout(TioDeck *d)
{
    cancel_edit(d);
    /* Only the macro viewport wraps. Let a real GtkBoxLayout reserve its
     * share of the bottom row, and explicitly stack every key in the side dock.
     * GtkOrientable setters must never be used on the custom wrap layout. */
    gtk_orientable_set_orientation(GTK_ORIENTABLE(d->root),
        d->right ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
    if (d->keys_right != d->right) {
        d->keys = d->right ? gtk_box_new(GTK_ORIENTATION_VERTICAL, 6) : tio_adaptive_wrap_box_new(6);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(d->scroll), d->keys);
        d->keys_right = d->right;
    }
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(d->scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(d->scroll), !d->right);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(d->scroll), !d->right);
    gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(d->scroll), d->right ? 180 : 80);
    gtk_scrolled_window_set_max_content_width(GTK_SCROLLED_WINDOW(d->scroll), d->right ? -1 : 520);
    gtk_widget_set_vexpand(d->root, d->right);
    gtk_widget_set_hexpand(d->root, !d->right);
    gtk_widget_set_hexpand(d->scroll, !d->right); gtk_widget_set_vexpand(d->scroll, d->right);
    gtk_widget_set_size_request(d->scroll, d->right ? 180 : -1, -1);
    if (d->bottom && d->side) {
        GtkWidget *target = d->right ? d->side : d->bottom;
        GtkWidget *parent = gtk_widget_get_parent(d->root);
        if (parent != target) {
            g_object_ref(d->root); if (parent) gtk_box_remove(GTK_BOX(parent), d->root);
            gtk_box_append(GTK_BOX(target), d->root); g_object_unref(d->root);
        }
        gtk_widget_set_visible(d->side, d->right && !d->collapsed && gtk_widget_get_visible(d->bottom));
    }
    gtk_widget_set_visible(d->root, !d->collapsed);
    rows(d);
}
static void action(GtkButton *b, gpointer data)
{
    TioDeck *d = data; if (!d->config) return;
    const char *op = g_object_get_data(G_OBJECT(b), "action");
    if (!strcmp(op, "dock")) { d->right = !d->right; d->collapsed = FALSE; layout(d); return; }
    if (!strcmp(op, "collapse")) {
        GtkWidget *trigger = d->bottom ? g_object_get_data(G_OBJECT(d->bottom), "tio-commands-toggle") : NULL;
        if (trigger) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(trigger), FALSE);
        else d->collapsed = !d->collapsed;
        layout(d); return;
    }
    if (!strcmp(op, "edit")) { editor_open(d, TRUE); return; }
    if (!strcmp(op, "cancel")) { cancel_edit(d); return; }
    if (!strcmp(op, "send") || !strcmp(op, "load")) {
        send_selected(d, !strcmp(op, "load")); gtk_popover_popdown(GTK_POPOVER(d->context)); return;
    }
    if (!strcmp(op, "import") || !strcmp(op, "export")) { tio_deck_file(b, d); return; }
    TioQuickGroup *g = current(d); TioQuickCommand *c = selected(d);
    g_autoptr(GError) error = NULL;
    GPtrArray *old = tio_quick_groups_copy(d->config->quick_groups);
    gboolean ok = FALSE;
    guint gi = gtk_drop_down_get_selected(GTK_DROP_DOWN(d->group));
    const char *name = gtk_editable_get_text(GTK_EDITABLE(d->name));
    if (!strcmp(op, "group-add")) ok = tio_quick_group_add(d->config->quick_groups, name, &error) != NULL;
    else if (!strcmp(op, "group-rename")) ok = tio_quick_group_rename(d->config->quick_groups, gi, name, &error);
    else if (!strcmp(op, "group-delete") && g) { g_ptr_array_remove_index(d->config->quick_groups, gi); ok = TRUE; }
    else if (!strcmp(op, "delete") && c) { g_ptr_array_remove_index(g->commands, d->selected); ok = TRUE; }
    else if (!strcmp(op, "duplicate") && c) ok = tio_quick_command_set(g, g->commands->len, c, &error);
    else if ((!strcmp(op, "up") || !strcmp(op, "down")) && c) {
        gint next = (gint)d->selected + (!strcmp(op, "up") ? -1 : 1);
        if (next >= 0 && (guint)next < g->commands->len) {
            gpointer tmp = g->commands->pdata[next]; g->commands->pdata[next] = c;
            g->commands->pdata[d->selected] = tmp; ok = TRUE;
        }
    } else if (!strcmp(op, "save") && g && d->editing && gi == d->edit_group) {
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->payload));
        GtkTextIter start, end; gtk_text_buffer_get_bounds(buffer, &start, &end);
        g_autofree gchar *text = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
        TioQuickCommand value = {(gchar *)gtk_editable_get_text(GTK_EDITABLE(d->label)), text,
            gtk_drop_down_get_selected(GTK_DROP_DOWN(d->mode)), gtk_drop_down_get_selected(GTK_DROP_DOWN(d->ending)),
            gtk_drop_down_get_selected(GTK_DROP_DOWN(d->crc)), gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(d->delay)),
            gtk_drop_down_get_selected(GTK_DROP_DOWN(d->color)), 0};
        ok = tio_quick_command_set(g, d->edit_index == GTK_INVALID_LIST_POSITION ? g->commands->len : d->edit_index, &value, &error);
    }
    if (ok) {
        gboolean added = !strcmp(op, "group-add");
        if (tio_deck_commit(d, old) && added)
            gtk_drop_down_set_selected(GTK_DROP_DOWN(d->group), d->config->quick_groups->len - 1);
    }
    else { g_ptr_array_unref(old); tio_deck_status(d, error ? error->message : tio_deck_tr(d, "Select a command or group")); }
}
static GtkWidget *entry(TioDeck *d, GtkWidget *box, const char *id)
{
    GtkWidget *e = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(e), tio_deck_tr(d, id));
    g_object_set_data(G_OBJECT(e), "i18n-placeholder", (gpointer)id);
    gtk_widget_set_tooltip_text(e, tio_deck_tr(d, id)); gtk_box_append(GTK_BOX(box), e); return e;
}
static GtkWidget *choice(TioDeck *d, GtkGrid *grid, int row_idx, const char *id, const char *const *options)
{
    GtkWidget *label = gtk_label_new(tio_deck_tr(d, id));
    g_object_set_data(G_OBJECT(label), "i18n-label", (gpointer)id);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    tio_ui_wrap_label(GTK_LABEL(label), 12);
    GtkStringList *strings = gtk_string_list_new(NULL);
    for (guint i = 0; options[i]; ++i) gtk_string_list_append(strings, tio_deck_tr(d, options[i]));
    GtkWidget *drop = gtk_drop_down_new(G_LIST_MODEL(strings), NULL);
    for (guint i = 0; options[i]; ++i) {
        g_autofree gchar *key = g_strdup_printf("i18n-choice-%u", i);
        g_object_set_data(G_OBJECT(drop), key, (gpointer)options[i]);
    }
    tio_adaptive_dropdown_configure(GTK_DROP_DOWN(drop), FALSE);
    gtk_widget_set_hexpand(drop, TRUE);
    gtk_grid_attach(grid, label, 0, row_idx, 1, 1);
    gtk_grid_attach(grid, drop, 1, row_idx, 1, 1);
    return drop;
}
static GtkWidget *popup_scroll(GtkWidget *menu, GtkWidget **body, int max_w, int max_h)
{
    GtkWidget *pop = gtk_popover_new(); *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(*body, 6); gtk_widget_set_margin_bottom(*body, 6);
    gtk_widget_set_margin_start(*body, 6); gtk_widget_set_margin_end(*body, 6);
    GtkWidget *sc = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(sc), TRUE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sc), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sc), max_h);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), tio_ui_clamp_width(*body, max_w));
    gtk_popover_set_child(GTK_POPOVER(pop), sc);
    if (menu) gtk_menu_button_set_popover(GTK_MENU_BUTTON(menu), pop);
    return pop;
}
static GtkWidget *popup(GtkWidget *menu, GtkWidget **body)
{
    GtkWidget *pop = gtk_popover_new(); *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(*body, 6); gtk_widget_set_margin_bottom(*body, 6);
    gtk_widget_set_margin_start(*body, 6); gtk_widget_set_margin_end(*body, 6);
    gtk_popover_set_child(GTK_POPOVER(pop), *body);
    if (menu) gtk_menu_button_set_popover(GTK_MENU_BUTTON(menu), pop);
    return pop;
}
static void group_item_setup(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
    (void)factory; (void)data;
    GtkWidget *label = gtk_label_new(NULL);
    g_object_set_data(G_OBJECT(label), "user-content", GINT_TO_POINTER(1));
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_NONE);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    /* Bound both the selected row and popup rows independently of the name's
     * length. The entire literal name remains reachable by horizontal scroll. */
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(scroll), 140);
    gtk_scrolled_window_set_max_content_width(GTK_SCROLLED_WINDOW(scroll), 140);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), FALSE);
    gtk_widget_set_size_request(scroll, 140, -1);
    gtk_widget_set_focusable(scroll, TRUE);
    g_object_set_data(G_OBJECT(scroll), "user-content", GINT_TO_POINTER(1));
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), label);
    gtk_list_item_set_child(item, scroll);
}
static void group_item_bind(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
    (void)factory; (void)data;
    GtkStringObject *value = gtk_list_item_get_item(item);
    GtkWidget *scroll = gtk_list_item_get_child(item);
    GtkWidget *viewport = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scroll));
    GtkWidget *label = GTK_IS_VIEWPORT(viewport) ? gtk_viewport_get_child(GTK_VIEWPORT(viewport)) : viewport;
    if (value) {
        const char *name = gtk_string_object_get_string(value);
        gtk_label_set_text(GTK_LABEL(label), name); gtk_widget_set_tooltip_text(label, name);
        gtk_widget_set_size_request(label, -1, -1);
        int natural;
        gtk_widget_measure(label, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &natural, NULL, NULL);
        gtk_widget_set_size_request(label, natural, -1);
        gtk_adjustment_set_value(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll)), 0);
    }
}
static void free_deck(gpointer data)
{
    TioDeck *d = data;
    if (d->bottom) g_object_remove_weak_pointer(G_OBJECT(d->bottom), (gpointer *)&d->bottom);
    if (d->side) g_object_remove_weak_pointer(G_OBJECT(d->side), (gpointer *)&d->side);
    if (d->anchor) g_object_remove_weak_pointer(G_OBJECT(d->anchor), (gpointer *)&d->anchor);
    g_free(d);
}
GtkWidget *tio_command_deck_new(GtkWidget *page, TioSessionConfig *config,
                               const TioCommandDeckCallbacks *callbacks, gpointer data)
{
    g_return_val_if_fail(page && config && callbacks, NULL);
    TioDeck *d = g_new0(TioDeck, 1); d->page = page; d->config = config; d->cb = *callbacks; d->data = data;
    tio_quick_groups_ensure(config);
    d->root = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(d->root, "compact-controls");
    gtk_widget_set_hexpand(d->root, TRUE);
    g_object_set_data_full(G_OBJECT(d->root), "tio-deck", d, free_deck);
    g_object_set_data(G_OBJECT(page), "tio-command-deck", d->root);
    d->group = gtk_drop_down_new(NULL, NULL); gtk_widget_set_tooltip_text(d->group, tio_deck_tr(d, "Command groups"));
    gtk_widget_set_valign(d->group, GTK_ALIGN_START);
    g_object_set_data(G_OBJECT(d->group), "user-content", GINT_TO_POINTER(1));
    /* Group names are unbounded user text, unlike the finite editor choices. */
    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(group_item_setup), NULL);
    g_signal_connect(factory, "bind", G_CALLBACK(group_item_bind), NULL);
    gtk_drop_down_set_factory(GTK_DROP_DOWN(d->group), factory);
    gtk_drop_down_set_list_factory(GTK_DROP_DOWN(d->group), factory); g_object_unref(factory);
    gtk_box_append(GTK_BOX(d->root), d->group);
    g_signal_connect(d->group, "notify::selected", G_CALLBACK(group_changed), d);
    d->keys = tio_adaptive_wrap_box_new(6); d->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(d->scroll), d->keys);
    gtk_box_append(GTK_BOX(d->root), d->scroll);
    d->controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4); gtk_box_append(GTK_BOX(d->root), d->controls);
    gtk_widget_set_valign(d->controls, GTK_ALIGN_START);
    d->add = gtk_menu_button_new(); gtk_menu_button_set_label(GTK_MENU_BUTTON(d->add), "+");
    gtk_widget_set_tooltip_text(d->add, tio_deck_tr(d, "Add command")); gtk_box_append(GTK_BOX(d->controls), d->add);
    GtkWidget *body; d->editor = popup_scroll(d->add, &body, 520, 540);
    d->label = entry(d, body, "Command name");
    d->payload = gtk_text_view_new(); gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(d->payload), GTK_WRAP_WORD_CHAR);
    g_object_set_data(G_OBJECT(d->payload), "user-content", GINT_TO_POINTER(1));
    gtk_widget_set_tooltip_text(d->payload, tio_deck_tr(d, "Payload"));
    GtkWidget *ps = gtk_scrolled_window_new(); gtk_widget_set_size_request(ps, 270, 80);
    gtk_widget_add_css_class(ps, "tio-well-frame");
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(ps), d->payload); gtk_box_append(GTK_BOX(body), ps);
    const char *modes[] = {"Text escapes", "HEX", "Literal text", NULL}, *endings[] = {"None", "LF", "CR", "CR+LF", NULL};
    const char *crcs[] = {"None", "CRC8", "MODBUS", "CRC32", "Sum8", "XOR", NULL};
    const char *colors[] = {"None", "Orange", "Green", "Blue", "Purple", "Red", NULL};
    GtkWidget *form = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(form), 8);
    gtk_grid_set_row_spacing(GTK_GRID(form), 6);
    d->mode = choice(d, GTK_GRID(form), 0, "Mode", modes);
    d->ending = choice(d, GTK_GRID(form), 1, "Line ending", endings);
    d->crc = choice(d, GTK_GRID(form), 2, "CRC", crcs);
    d->color = choice(d, GTK_GRID(form), 3, "Color", colors);
    GtkWidget *delay_lbl = gtk_label_new(tio_deck_tr(d, "Delay (ms)"));
    gtk_label_set_xalign(GTK_LABEL(delay_lbl), 0);
    tio_ui_wrap_label(GTK_LABEL(delay_lbl), 12);
    d->delay = gtk_spin_button_new_with_range(0, 60000, 1);
    gtk_widget_set_hexpand(d->delay, TRUE);
    gtk_grid_attach(GTK_GRID(form), delay_lbl, 0, 4, 1, 1);
    gtk_grid_attach(GTK_GRID(form), d->delay, 1, 4, 1, 1);
    gtk_box_append(GTK_BOX(body), form);
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(actions, GTK_ALIGN_END);
    gtk_widget_set_margin_top(actions, 4);
    gtk_box_append(GTK_BOX(body), actions);
    button(d, actions, "Cancel", "cancel");
    GtkWidget *save_btn = button(d, actions, "Save command", "save");
    gtk_widget_add_css_class(save_btn, "suggested-action");
    g_signal_connect(d->editor, "notify::visible", G_CALLBACK(editor_show), d);
    GtkWidget *menu = gtk_menu_button_new(); gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(menu), "open-menu-symbolic");
    gtk_widget_set_tooltip_text(menu, tio_deck_tr(d, "Command groups")); gtk_box_append(GTK_BOX(d->controls), menu);
    d->manage = popup(menu, &body); d->name = entry(d, body, "Group name");
    const char *labels[] = {"Add group", "Rename group", "Delete group", "Import JSON", "Export JSON", "Bottom / right dock", "Hide"};
    const char *ops[] = {"group-add", "group-rename", "group-delete", "import", "export", "dock", "collapse"};
    for (guint i = 0; i < G_N_ELEMENTS(ops); ++i) button(d, body, labels[i], ops[i]);
    button(d, body, "Cancel", "cancel");
    d->context = popup(NULL, &body); gtk_widget_set_parent(d->context, d->root);
    const char *cl[] = {"Edit", "Duplicate", "Delete command", "Send once", "Load into timed auto-send", "Move up", "Move down"};
    const char *co[] = {"edit", "duplicate", "delete", "send", "load", "up", "down"};
    for (guint i = 0; i < G_N_ELEMENTS(co); ++i) button(d, body, cl[i], co[i]);
    d->status = gtk_label_new(""); gtk_label_set_wrap(GTK_LABEL(d->status), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(d->status), 24); gtk_box_append(GTK_BOX(d->root), d->status);
    tio_deck_status(d, ""); tio_deck_rebuild(d); layout(d); return d->root;
}
static void restore(GtkButton *b, gpointer root)
{
    (void)b; TioDeck *d = g_object_get_data(G_OBJECT(root), "tio-deck");
    if (d && d->config) { d->collapsed = !d->collapsed; layout(d); }
}
static void commands_visibility(GObject *bottom, GParamSpec *spec, gpointer root)
{
    (void)spec;
    TioDeck *d = g_object_get_data(G_OBJECT(root), "tio-deck");
    if (!d) return;
    if (!gtk_widget_get_visible(GTK_WIDGET(bottom))) cancel_edit(d);
    if (d->side)
        gtk_widget_set_visible(d->side, d->right && !d->collapsed && gtk_widget_get_visible(GTK_WIDGET(bottom)));
}
void tio_command_deck_mount(GtkWidget *deck, GtkWidget *bottom, GtkWidget *side)
{
    g_return_if_fail(GTK_IS_BOX(bottom) && GTK_IS_BOX(side) && !gtk_widget_get_parent(deck));
    TioDeck *d = g_object_get_data(G_OBJECT(deck), "tio-deck"); g_return_if_fail(d && !d->bottom);
    d->bottom = bottom; d->side = side;
    g_signal_connect_object(bottom, "notify::visible", G_CALLBACK(commands_visibility), deck, 0);
    g_object_add_weak_pointer(G_OBJECT(bottom), (gpointer *)&d->bottom);
    g_object_add_weak_pointer(G_OBJECT(side), (gpointer *)&d->side);
    d->anchor = gtk_button_new_with_label(tio_deck_tr(d, "Command groups"));
    g_object_set_data(G_OBJECT(d->anchor), "i18n-label", "Command groups");
    g_object_add_weak_pointer(G_OBJECT(d->anchor), (gpointer *)&d->anchor);
    /* The bottom handle keeps a hidden/right deck alive without a reference cycle. */
    g_object_set_data_full(G_OBJECT(d->anchor), "deck-owner", g_object_ref_sink(deck), g_object_unref);
    g_signal_connect_object(d->anchor, "clicked", G_CALLBACK(restore), deck, 0);
    gtk_box_append(GTK_BOX(bottom), d->anchor);
    /* Adjacent actions keep their natural button height when macro keys
     * occupy multiple rows inside the deck. */
    for (GtkWidget *child = gtk_widget_get_first_child(bottom); child;
         child = gtk_widget_get_next_sibling(child))
        gtk_widget_set_valign(child, GTK_ALIGN_START);
    d->right = FALSE; d->collapsed = FALSE; layout(d);
}
void tio_command_deck_page_shutdown(GtkWidget *page)
{
    GtkWidget *deck = g_object_get_data(G_OBJECT(page), "tio-command-deck");
    if (deck) tio_command_deck_shutdown(deck);
    g_object_set_data(G_OBJECT(page), "tio-command-deck", NULL);
}
void tio_command_deck_page_refresh(GtkWidget *page)
{
    GtkWidget *deck = g_object_get_data(G_OBJECT(page), "tio-command-deck");
    if (deck) tio_command_deck_refresh(deck);
}
