/* SPDX-License-Identifier: GPL-3.0-only */
#include "ui_adaptive_bar.h"

typedef struct {
    GtkWidget *widget;                 /* owned across reparenting */
    int priority;
    int width, height;
    gulong visible_handler;
    gboolean overflow;
} TioBarItem;

typedef struct {
    GtkWidget parent_instance;
    GPtrArray *items;
    GtkWidget *button, *popover, *overflow_box, *restore_focus, *measure_proxy;
    int spacing, allocated_width, button_width, button_height;
    guint sync_id;
    gboolean disposing;
} TioAdaptiveBar;

typedef GtkWidgetClass TioAdaptiveBarClass;
G_DEFINE_TYPE(TioAdaptiveBar, tio_adaptive_bar, GTK_TYPE_WIDGET)

static void schedule_sync(TioAdaptiveBar *self);

/* GtkEntry and GtkSearchEntry base their requisition on width-chars. Reserve
 * enough for the localized hint even while the entry contains a (scrollable)
 * user value. The difference between entry and delegate requests includes
 * icons and the outer CSS box. Account for GtkText's own insets separately. */
static const char *editable_placeholder_text(GtkWidget *widget)
{
    if (GTK_IS_ENTRY(widget)) return gtk_entry_get_placeholder_text(GTK_ENTRY(widget));
    if (GTK_IS_SEARCH_ENTRY(widget)) return gtk_search_entry_get_placeholder_text(GTK_SEARCH_ENTRY(widget));
    return NULL;
}

static int entry_placeholder_width(GtkWidget *entry, int entry_width)
{
    const char *hint = editable_placeholder_text(entry);
    if (!hint || !*hint) return entry_width;
    GtkWidget *text = GTK_WIDGET(gtk_editable_get_delegate(GTK_EDITABLE(entry)));
    if (!text) return entry_width;
    int text_width;
    gtk_widget_measure(text, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &text_width, NULL, NULL);
    GtkWidget *label = gtk_widget_get_first_child(text);
    g_autoptr(PangoLayout) layout = label && GTK_IS_LABEL(label)
        ? pango_layout_copy(gtk_label_get_layout(GTK_LABEL(label)))
        : gtk_widget_create_pango_layout(text, NULL);
    pango_layout_set_width(layout, -1);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_NONE);
    pango_layout_set_text(layout, hint, -1);
    PangoRectangle ink, logical;
    pango_layout_get_pixel_extents(layout, &ink, &logical);
    int hint_width = MAX(ink.x + ink.width, logical.x + logical.width) - MIN(ink.x, logical.x);
    GtkBorder pad, border;
    GtkStyleContext *style = gtk_widget_get_style_context(text);
    gtk_style_context_get_padding(style, &pad);
    gtk_style_context_get_border(style, &border);
    return entry_width + MAX(0, hint_width + pad.left + pad.right +
                                border.left + border.right - text_width);
}

static int natural_width(GtkWidget *widget)
{
    int width;
    gtk_widget_measure(widget, GTK_ORIENTATION_HORIZONTAL, -1,
                       NULL, &width, NULL, NULL);
    return (GTK_IS_ENTRY(widget) || GTK_IS_SEARCH_ENTRY(widget))
        ? entry_placeholder_width(widget, width) : width;
}

static int natural_height(GtkWidget *widget, int width)
{
    int height;
    gtk_widget_measure(widget, GTK_ORIENTATION_VERTICAL, width,
                       NULL, &height, NULL, NULL);
    return height;
}

/* No request is cached across layout passes: translations, style changes and
 * descendants (including controls in a closed popover) may change at any time.
 * The saved values only detect invalidation outside the bar's inline subtree. */
static void refresh_sizes(TioAdaptiveBar *self)
{
    self->button_width = natural_width(self->button);
    self->button_height = natural_height(self->button, self->button_width);
    for (guint i = 0; i < self->items->len; i++) {
        TioBarItem *item = g_ptr_array_index(self->items, i);
        item->width = item->height = 0;
        if (gtk_widget_get_visible(item->widget)) {
            item->width = natural_width(item->widget);
            item->height = natural_height(item->widget, item->width);
        }
    }
}

/* Drop the lowest priority first, including the button's width and every gap.
 * Do not backfill a lower-priority control ahead of a larger, higher-priority
 * control. gint64 keeps sums safe even with very large spacing/requests. */
static gboolean select_inline(TioAdaptiveBar *self, int width)
{
    gint64 used = 0;
    guint count = 0;
    for (guint i = 0; i < self->items->len; i++) {
        TioBarItem *item = g_ptr_array_index(self->items, i);
        item->overflow = FALSE;
        if (!gtk_widget_get_visible(item->widget)) continue;
        used += item->width + (count++ ? (gint64)self->spacing : 0);
    }
    if (used <= width) return FALSE;
    used += self->button_width + (count ? (gint64)self->spacing : 0);
    while (count && used > width) {
        TioBarItem *victim = NULL;
        for (guint i = 0; i < self->items->len; i++) {
            TioBarItem *item = g_ptr_array_index(self->items, i);
            if (!gtk_widget_get_visible(item->widget) || item->overflow) continue;
            if (!victim || item->priority <= victim->priority) victim = item;
        }
        victim->overflow = TRUE;
        used -= (gint64)victim->width + self->spacing;
        count--;
    }
    return TRUE;
}

/* GTK child requisition caches are separate from the bar's saved sizes. */
static void queue_resize_subtree(GtkWidget *widget)
{
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child))
        queue_resize_subtree(child);
    gtk_widget_queue_resize(widget);
}

static gboolean sync_parents(gpointer data)
{
    TioAdaptiveBar *self = data;
    self->sync_id = 0;
    if (self->disposing) return G_SOURCE_REMOVE;
    g_object_ref(self);
    refresh_sizes(self);
    gboolean overflow = select_inline(self, self->allocated_width);
    GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(self));
    GtkWidget *focus = self->restore_focus ? self->restore_focus
                                         : (root ? gtk_root_get_focus(root) : NULL);
    if (focus) g_object_ref(focus);
    g_clear_object(&self->restore_focus);
    gboolean moved_focus = FALSE;
    if (!overflow) gtk_popover_popdown(GTK_POPOVER(self->popover));

    GtkWidget *previous_inline = NULL, *previous_overflow = NULL;
    for (guint i = 0; i < self->items->len; i++) {
        TioBarItem *item = g_ptr_array_index(self->items, i);
        GtkWidget *control = item->widget;
        GtkWidget *parent = item->overflow ? self->overflow_box : GTK_WIDGET(self);
        gboolean parent_changed = gtk_widget_get_parent(control) != parent;
        if (parent_changed) {
            if (focus && (control == focus || gtk_widget_is_ancestor(focus, control)))
                moved_focus = TRUE;
            if (gtk_widget_get_parent(control) == self->overflow_box)
                gtk_box_remove(GTK_BOX(self->overflow_box), control);
            else
                gtk_widget_unparent(control);
            if (item->overflow)
                gtk_box_insert_child_after(GTK_BOX(parent), control, previous_overflow);
            else
                gtk_widget_insert_after(control, parent, previous_inline);
        } else if (item->overflow) {
            gtk_box_reorder_child_after(GTK_BOX(parent), control, previous_overflow);
        } else {
            gtk_widget_insert_after(control, parent, previous_inline);
        }
        gtk_widget_set_child_visible(control, TRUE);
        if (parent_changed) queue_resize_subtree(control);
        if (item->overflow) previous_overflow = control;
        else previous_inline = control;
    }
    gtk_widget_set_child_visible(self->button, overflow);
    if (moved_focus && focus) {
        if (!gtk_widget_get_mapped(focus) || !gtk_widget_grab_focus(focus))
            gtk_widget_grab_focus(self->button);
    }
    g_clear_object(&focus);
    /* Reparenting invalidates CSS and requests. This happens outside measure
     * and size_allocate; GTK ignores queue_resize during size_allocate. */
    gtk_widget_queue_resize(GTK_WIDGET(self));
    g_object_unref(self);
    return G_SOURCE_REMOVE;
}

static void schedule_sync(TioAdaptiveBar *self)
{
    if (!self->sync_id && !self->disposing)
        self->sync_id = g_idle_add_full(G_PRIORITY_HIGH_IDLE, sync_parents, self, NULL);
}

static void visibility_changed(GObject *object, GParamSpec *pspec, gpointer data)
{
    (void)object;
    (void)pspec;
    TioAdaptiveBar *self = data;
    gtk_widget_queue_resize(GTK_WIDGET(self));
    schedule_sync(self);
}

static void tio_adaptive_bar_measure(GtkWidget *widget, GtkOrientation orientation,
                                     int for_size, int *minimum, int *natural,
                                     int *min_baseline, int *nat_baseline)
{
    TioAdaptiveBar *self = (TioAdaptiveBar *)widget;
    (void)for_size;
    if (self->measure_proxy)
        gtk_widget_measure(self->measure_proxy, orientation, -1, NULL, NULL, NULL, NULL);
    refresh_sizes(self);
    gint64 width = 0;
    int height = 0;
    guint count = 0;
    for (guint i = 0; i < self->items->len; i++) {
        TioBarItem *item = g_ptr_array_index(self->items, i);
        if (!gtk_widget_get_visible(item->widget)) continue;
        width += item->width + (count++ ? (gint64)self->spacing : 0);
        if (gtk_widget_get_parent(item->widget) == widget)
            height = MAX(height, item->height);
    }
    if (orientation == GTK_ORIENTATION_HORIZONTAL) {
        *natural = (int)MIN(width, G_MAXINT);
        *minimum = count ? MIN(*natural, self->button_width) : 0;
    } else {
        /* A reparent is a GTK child-tree change and sync_parents queues a new
         * requisition. Only the actual inline children and visible trigger
         * consume row height. A closed menu has its own native allocation. */
        if (gtk_widget_get_child_visible(self->button)) height = MAX(height, self->button_height);
        *minimum = *natural = height;
    }
    if (min_baseline) *min_baseline = -1;
    if (nat_baseline) *nat_baseline = -1;
}

static void allocate_child(GtkWidget *parent, GtkWidget *child, int x,
                           int width, int height)
{
    int child_height = natural_height(child, width);
    GtkAllocation bounds = {
        gtk_widget_get_direction(parent) == GTK_TEXT_DIR_RTL
            ? gtk_widget_get_width(parent) - x - width : x,
        MAX(0, (height - child_height) / 2), width, child_height
    };
    gtk_widget_size_allocate(child, &bounds, -1);
}

static void tio_adaptive_bar_size_allocate(GtkWidget *widget, int width,
                                           int height, int baseline)
{
    TioAdaptiveBar *self = (TioAdaptiveBar *)widget;
    (void)baseline;
    self->allocated_width = width;
    refresh_sizes(self);
    gboolean overflow = select_inline(self, width);
    gboolean needs_sync = FALSE;
    GtkRoot *root = gtk_widget_get_root(widget);
    GtkWidget *focus = root ? gtk_root_get_focus(root) : NULL;
    int expanders = 0;
    gint64 spare = width - (overflow ? self->button_width : 0);
    guint count = overflow ? 1 : 0;
    for (guint i = 0; i < self->items->len; i++) {
        TioBarItem *item = g_ptr_array_index(self->items, i);
        if (item->overflow || !gtk_widget_get_visible(item->widget)) continue;
        spare -= item->width + (count++ ? (gint64)self->spacing : 0);
        if (gtk_widget_compute_expand(item->widget, GTK_ORIENTATION_HORIZONTAL)) expanders++;
    }
    gint64 x = 0;
    for (guint i = 0; i < self->items->len; i++) {
        TioBarItem *item = g_ptr_array_index(self->items, i);
        gboolean inline_parent = gtk_widget_get_parent(item->widget) == widget;
        if (inline_parent == item->overflow) needs_sync = TRUE;
        if (inline_parent && item->overflow && focus &&
            (focus == item->widget || gtk_widget_is_ancestor(focus, item->widget)))
            g_set_object(&self->restore_focus, focus);
        if (inline_parent)
            gtk_widget_set_child_visible(item->widget, !item->overflow);
        if (item->overflow || !gtk_widget_get_visible(item->widget)) continue;
        int child_width = item->width;
        if (gtk_widget_compute_expand(item->widget, GTK_ORIENTATION_HORIZONTAL) && expanders) {
            int extra = (int)(MAX(spare, 0) / expanders--);
            child_width += extra;
            spare -= extra;
        }
        if (inline_parent)
            allocate_child(widget, item->widget, (int)MIN(x, G_MAXINT), child_width, height);
        x += (gint64)child_width + self->spacing;
    }
    gtk_widget_set_child_visible(self->button, overflow);
    if (overflow)
        allocate_child(widget, self->button, (int)MIN(x, G_MAXINT), self->button_width, height);
    if (needs_sync) schedule_sync(self);
}

static void tio_adaptive_bar_snapshot(GtkWidget *widget, GtkSnapshot *snapshot)
{
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child))
        if (gtk_widget_get_visible(child) && gtk_widget_get_child_visible(child))
            gtk_widget_snapshot_child(widget, child, snapshot);
}

static void tio_adaptive_bar_dispose(GObject *object)
{
    TioAdaptiveBar *self = (TioAdaptiveBar *)object;
    self->disposing = TRUE;
    g_clear_object(&self->restore_focus);
    if (self->sync_id) {
        g_source_remove(self->sync_id);
        self->sync_id = 0;
    }
    if (self->items) {
        for (guint i = 0; i < self->items->len; i++) {
            TioBarItem *item = g_ptr_array_index(self->items, i);
            g_signal_handler_disconnect(item->widget, item->visible_handler);
            if (gtk_widget_get_parent(item->widget) == self->overflow_box)
                gtk_box_remove(GTK_BOX(self->overflow_box), item->widget);
            else if (gtk_widget_get_parent(item->widget) == GTK_WIDGET(self))
                gtk_widget_unparent(item->widget);
            g_object_unref(item->widget);
        }
        g_clear_pointer(&self->items, g_ptr_array_unref);
    }
    if (self->measure_proxy) {
        gtk_widget_unparent(self->measure_proxy);
        self->measure_proxy = NULL;
    }
    if (self->button) {
        gtk_widget_unparent(self->button);
        self->button = self->popover = self->overflow_box = NULL;
    }
    G_OBJECT_CLASS(tio_adaptive_bar_parent_class)->dispose(object);
}

static void tio_adaptive_bar_class_init(TioAdaptiveBarClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = tio_adaptive_bar_dispose;
    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS(klass);
    widget_class->measure = tio_adaptive_bar_measure;
    widget_class->size_allocate = tio_adaptive_bar_size_allocate;
    widget_class->snapshot = tio_adaptive_bar_snapshot;
    gtk_widget_class_set_css_name(widget_class, "tioadaptivebar");
    gtk_widget_class_set_accessible_role(widget_class, GTK_ACCESSIBLE_ROLE_GROUP);
}

static void tio_adaptive_bar_init(TioAdaptiveBar *self)
{
    self->items = g_ptr_array_new_with_free_func(g_free);
    self->button = gtk_menu_button_new();
    gtk_widget_add_css_class(self->button, "tio-overflow");
    gtk_menu_button_set_label(GTK_MENU_BUTTON(self->button), "⋯");
    gtk_menu_button_set_always_show_arrow(GTK_MENU_BUTTON(self->button), FALSE);
    gtk_accessible_update_property(GTK_ACCESSIBLE(self->button),
                                   GTK_ACCESSIBLE_PROPERTY_LABEL, "More controls", -1);
    self->popover = gtk_popover_new();
    self->overflow_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_start(self->overflow_box, 6);
    gtk_widget_set_margin_end(self->overflow_box, 6);
    gtk_widget_set_margin_top(self->overflow_box, 6);
    gtk_widget_set_margin_bottom(self->overflow_box, 6);
    gtk_popover_set_child(GTK_POPOVER(self->popover), self->overflow_box);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(self->button), self->popover);
    gtk_widget_set_parent(self->button, GTK_WIDGET(self));
    gtk_widget_set_child_visible(self->button, FALSE);
    /* Queue resize on the bar even when a resized descendant is on a closed,
     * separate popup surface. GTK size groups propagate requisition changes
     * between members. The zero-content proxy never contributes to layout. */
    self->measure_proxy = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_parent(self->measure_proxy, GTK_WIDGET(self));
    gtk_widget_set_child_visible(self->measure_proxy, FALSE);
    GtkSizeGroup *group = gtk_size_group_new(GTK_SIZE_GROUP_BOTH);
    gtk_size_group_add_widget(group, self->measure_proxy);
    gtk_size_group_add_widget(group, self->overflow_box);
    g_object_unref(group);
}

GtkWidget *tio_adaptive_bar_new(int spacing)
{
    TioAdaptiveBar *self = g_object_new(tio_adaptive_bar_get_type(), NULL);
    self->spacing = MAX(0, spacing);
    return GTK_WIDGET(self);
}

void tio_adaptive_bar_append(GtkWidget *bar, GtkWidget *control, int priority)
{
    g_return_if_fail(G_TYPE_CHECK_INSTANCE_TYPE(bar, tio_adaptive_bar_get_type()));
    g_return_if_fail(GTK_IS_WIDGET(control));
    g_return_if_fail(gtk_widget_get_parent(control) == NULL);
    g_return_if_fail(control != bar && !gtk_widget_is_ancestor(bar, control));
    TioAdaptiveBar *self = (TioAdaptiveBar *)bar;
    g_return_if_fail(!self->disposing);
    TioBarItem *item = g_new0(TioBarItem, 1);
    item->widget = g_object_ref_sink(control);
    item->priority = priority;
    item->visible_handler = g_signal_connect(control, "notify::visible",
                                             G_CALLBACK(visibility_changed), self);
    g_ptr_array_add(self->items, item);
    gtk_widget_insert_before(control, bar, self->button);
    gtk_widget_queue_resize(bar);
}
