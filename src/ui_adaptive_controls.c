/* SPDX-License-Identifier: GPL-3.0-only */
#include "ui_adaptive_controls.h"
#include "ui_wrap_layout.h"

typedef struct {
    GObject *item;
    gulong notify;
    GtkExpressionWatch *watch;
} TioAdaptiveItem;

typedef struct {
    GListModel *model;
    gulong changed;
    GPtrArray *items;
    gboolean path;
} TioAdaptiveDropdown;

static const char dropdown_key[] = "tio-adaptive-dropdown";
static const char tooltip_key[] = "tio-adaptive-path-tooltip";

GtkWidget *tio_adaptive_wrap_box_new(int gap)
{
    return tio_ui_wrap_row(MAX(0, gap));
}

void tio_adaptive_wrap_box_append(GtkWidget *box, GtkWidget *child)
{
    g_return_if_fail(GTK_IS_BOX(box));
    g_return_if_fail(GTK_IS_WIDGET(child));
    gtk_box_append(GTK_BOX(box), child);
}

void tio_adaptive_label_configure(GtkLabel *label)
{
    g_return_if_fail(GTK_IS_LABEL(label));
    tio_ui_wrap_label(label, -1);
}

/* Traverse only the displayed branch of stacks. In particular, a dropdown's
 * hidden placeholder must not supply the selected font or text metrics. */
static GtkLabel *selected_label(GtkWidget *widget)
{
    if (GTK_IS_LABEL(widget)) return GTK_LABEL(widget);
    if (GTK_IS_POPOVER(widget)) return NULL;
    if (GTK_IS_STACK(widget)) {
        GtkWidget *child = gtk_stack_get_visible_child(GTK_STACK(widget));
        return child ? selected_label(child) : NULL;
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child)) {
        if (!gtk_widget_get_visible(child)) continue;
        GtkLabel *label = selected_label(child);
        if (label) return label;
    }
    return NULL;
}

static void configure_labels(GtkWidget *widget, GtkLabel *path_label)
{
    if (GTK_IS_LABEL(widget)) {
        GtkLabel *label = GTK_LABEL(widget);
        gboolean path = label == path_label;
        PangoEllipsizeMode mode = path ? PANGO_ELLIPSIZE_MIDDLE : PANGO_ELLIPSIZE_NONE;
        if (gtk_label_get_ellipsize(label) != mode) gtk_label_set_ellipsize(label, mode);
        if (gtk_label_get_width_chars(label) != -1) gtk_label_set_width_chars(label, -1);
        if (gtk_label_get_max_width_chars(label) != -1) gtk_label_set_max_width_chars(label, -1);
        /* Keep factory-defined wrapping, markup, attributes and bindings.
         * A path must be a single display line for ellipsization to work. */
        if (path && gtk_label_get_wrap(label)) gtk_label_set_wrap(label, FALSE);
        /* Preserve application tooltips when toggling the path policy off.
         * An empty saved string also marks an originally absent tooltip. */
        const char *saved = g_object_get_data(G_OBJECT(label), tooltip_key);
        if (path) {
            if (!saved) {
                const char *markup = gtk_widget_get_tooltip_markup(widget);
                g_object_set_data_full(G_OBJECT(label), tooltip_key,
                                      g_strdup(markup ? markup : ""), g_free);
            }
            const char *text = gtk_label_get_text(label);
            if (g_strcmp0(gtk_widget_get_tooltip_text(widget), text) != 0)
                gtk_widget_set_tooltip_text(widget, text);
        } else if (saved) {
            gtk_widget_set_tooltip_markup(widget, *saved ? saved : NULL);
            g_object_set_data(G_OBJECT(label), tooltip_key, NULL);
        }
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child)) {
        /* Popup rows remain fully readable even for a path selector. */
        configure_labels(child, path_label);
    }
}

static void dropdown_refresh(GtkDropDown *dropdown)
{
    TioAdaptiveDropdown *state = g_object_get_data(G_OBJECT(dropdown), dropdown_key);
    if (!state) return;
    configure_labels(GTK_WIDGET(dropdown),
        state->path ? selected_label(GTK_WIDGET(dropdown)) : NULL);
    gtk_widget_queue_resize(GTK_WIDGET(dropdown));
}

static void item_notify(GObject *item, GParamSpec *pspec, gpointer data)
{
    (void)item; (void)pspec;
    dropdown_refresh(GTK_DROP_DOWN(data));
}

static void expression_changed(gpointer data)
{
    dropdown_refresh(GTK_DROP_DOWN(data));
}

static void item_free(gpointer data)
{
    TioAdaptiveItem *item = data;
    if (item->watch) {
        gtk_expression_watch_unwatch(item->watch);
        gtk_expression_watch_unref(item->watch);
    }
    if (item->notify) g_signal_handler_disconnect(item->item, item->notify);
    g_object_unref(item->item);
    g_free(item);
}

static void watch_items(GtkDropDown *dropdown)
{
    TioAdaptiveDropdown *state = g_object_get_data(G_OBJECT(dropdown), dropdown_key);
    g_ptr_array_set_size(state->items, 0);
    if (!state->model) return;
    GtkExpression *expression = gtk_drop_down_get_expression(dropdown);
    guint count = g_list_model_get_n_items(state->model);
    for (guint i = 0; i < count; i++) {
        GObject *object = g_list_model_get_item(state->model, i);
        if (!object) continue;
        TioAdaptiveItem *item = g_new0(TioAdaptiveItem, 1);
        item->item = object;
        item->notify = g_signal_connect(object, "notify", G_CALLBACK(item_notify), dropdown);
        if (expression) {
            item->watch = gtk_expression_watch(expression, object, expression_changed, dropdown, NULL);
            gtk_expression_watch_ref(item->watch);
        }
        g_ptr_array_add(state->items, item);
    }
}

static void model_changed(GListModel *model, guint position, guint removed, guint added, gpointer data)
{
    (void)model; (void)position; (void)removed; (void)added;
    watch_items(GTK_DROP_DOWN(data));
    dropdown_refresh(GTK_DROP_DOWN(data));
}

static void dropdown_notify(GObject *object, GParamSpec *pspec, gpointer data)
{
    (void)data;
    GtkDropDown *dropdown = GTK_DROP_DOWN(object);
    TioAdaptiveDropdown *state = g_object_get_data(object, dropdown_key);
    if (g_str_equal(pspec->name, "model")) {
        if (state->changed) g_signal_handler_disconnect(state->model, state->changed);
        state->changed = 0;
        g_set_object(&state->model, gtk_drop_down_get_model(dropdown));
        if (state->model)
            state->changed = g_signal_connect(state->model, "items-changed", G_CALLBACK(model_changed), dropdown);
        watch_items(dropdown);
    } else if (g_str_equal(pspec->name, "expression")) {
        watch_items(dropdown);
    }
    dropdown_refresh(dropdown);
}

static void dropdown_free(gpointer data)
{
    TioAdaptiveDropdown *state = data;
    if (state->changed) g_signal_handler_disconnect(state->model, state->changed);
    g_ptr_array_unref(state->items);
    g_clear_object(&state->model);
    g_free(state);
}

static char *item_text(GtkDropDown *dropdown, GObject *item)
{
    GtkExpression *expression = gtk_drop_down_get_expression(dropdown);
    if (expression) {
        GValue value = G_VALUE_INIT;
        char *text = NULL;
        if (gtk_expression_evaluate(expression, item, &value) && G_VALUE_HOLDS_STRING(&value))
            text = g_value_dup_string(&value);
        if (G_IS_VALUE(&value)) g_value_unset(&value);
        return text;
    }
    return GTK_IS_STRING_OBJECT(item) ? g_strdup(gtk_string_object_get_string(GTK_STRING_OBJECT(item))) : NULL;
}

/* Use the selected label's complete font/attributes/language, not a layout
 * created from the dropdown (whose CSS font may differ from its label's).
 * Include overhanging ink as well as the logical advance. */
static int text_extent(PangoLayout *layout, const char *text, GtkOrientation orientation)
{
    PangoRectangle ink, logical;
    pango_layout_set_text(layout, text ? text : "", -1);
    pango_layout_get_pixel_extents(layout, &ink, &logical);
    if (orientation == GTK_ORIENTATION_HORIZONTAL)
        return MAX(ink.x + ink.width, logical.x + logical.width) - MIN(0, MIN(ink.x, logical.x));
    return MAX(ink.y + ink.height, logical.y + logical.height) - MIN(0, MIN(ink.y, logical.y));
}

static GtkSizeRequestMode dropdown_request_mode(GtkWidget *widget)
{
    (void)widget;
    return GTK_SIZE_REQUEST_CONSTANT_SIZE;
}

static void dropdown_measure(GtkWidget *widget, GtkOrientation orientation, int for_size,
                             int *minimum, int *natural, int *min_baseline, int *nat_baseline)
{
    /* Delegate the actual button/chrome and vertical metrics to GTK. Do not
     * replace a custom selected/list factory, select another item, or emit
     * factory bind signals to obtain a width. */
    GTK_WIDGET_GET_CLASS(widget)->measure(widget, orientation, for_size,
                                         minimum, natural, min_baseline, nat_baseline);
    /* The selected child's native vertical request already includes the
     * mixed-script CSS minimum. Adding fallback ascent again inflates rows. */
    if (orientation == GTK_ORIENTATION_VERTICAL) return;
    GtkDropDown *dropdown = GTK_DROP_DOWN(widget);
    TioAdaptiveDropdown *state = g_object_get_data(G_OBJECT(widget), dropdown_key);
    GtkLabel *label = selected_label(widget);
    if (!label || !state->model) return;
    PangoLayout *layout = pango_layout_copy(gtk_label_get_layout(label));
    pango_layout_set_width(layout, -1);
    pango_layout_set_height(layout, -1);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_NONE);
    /* Subtract the selected model text, rather than the whole label, so a
     * custom factory's prefix, suffix, icon, spacing and GTK chrome survive. */
    GObject *selected = gtk_drop_down_get_selected_item(dropdown);
    char *current = selected ? item_text(dropdown, selected) : NULL;
    const char *shown = current ? current : gtk_label_get_text(label);
    PangoRectangle shown_logical;
    pango_layout_set_text(layout, shown ? shown : "", -1);
    pango_layout_get_pixel_extents(layout, NULL, &shown_logical);
    int current_logical = orientation == GTK_ORIENTATION_HORIZONTAL ? shown_logical.width : shown_logical.height;
    int chrome = MAX(0, *natural - current_logical);
    int largest = text_extent(layout, shown, orientation);
    guint count = g_list_model_get_n_items(state->model);
    for (guint i = 0; i < count; i++) {
        GObject *item = g_list_model_get_item(state->model, i);
        if (!item) continue;
        char *text = item_text(dropdown, item);
        if (text) largest = MAX(largest, text_extent(layout, text, orientation));
        g_free(text);
        g_object_unref(item);
    }
    if (state->path) {
        int path_cap = text_extent(layout, "000000000000", orientation);
        *natural = MAX(*minimum, chrome + MIN(largest, path_cap));
    } else {
        *minimum = *natural = MAX(*natural, chrome + largest);
    }
    g_free(current);
    g_object_unref(layout);
}

static void dropdown_allocate(GtkWidget *widget, int width, int height, int baseline)
{
    /* Keep GTK's popup sizing, placement and button allocation behavior. */
    GTK_WIDGET_GET_CLASS(widget)->size_allocate(widget, width, height, baseline);
}

void tio_adaptive_dropdown_configure(GtkDropDown *dropdown, gboolean path)
{
    g_return_if_fail(GTK_IS_DROP_DOWN(dropdown));
    TioAdaptiveDropdown *state = g_object_get_data(G_OBJECT(dropdown), dropdown_key);
    if (!state) {
        state = g_new0(TioAdaptiveDropdown, 1);
        state->items = g_ptr_array_new_with_free_func(item_free);
        state->path = path;
        g_object_set_data_full(G_OBJECT(dropdown), dropdown_key, state, dropdown_free);
        state->model = gtk_drop_down_get_model(dropdown);
        if (state->model) {
            g_object_ref(state->model);
            state->changed = g_signal_connect(state->model, "items-changed", G_CALLBACK(model_changed), dropdown);
        }
        watch_items(dropdown);
        g_signal_connect(dropdown, "notify", G_CALLBACK(dropdown_notify), NULL);
        g_signal_connect_swapped(dropdown, "map", G_CALLBACK(dropdown_refresh), dropdown);
        gtk_widget_set_layout_manager(GTK_WIDGET(dropdown),
            gtk_custom_layout_new(dropdown_request_mode, dropdown_measure, dropdown_allocate));
    }
    state->path = path;
    if (path) gtk_widget_add_css_class(GTK_WIDGET(dropdown), "tio-path-dropdown");
    else gtk_widget_remove_css_class(GTK_WIDGET(dropdown), "tio-path-dropdown");
    dropdown_refresh(dropdown);
}

static GdkMonitor *window_monitor(GtkWindow *window)
{
    GdkDisplay *display = gtk_widget_get_display(GTK_WIDGET(window));
    GtkWindow *anchor = window;
    while (anchor) {
        GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(anchor));
        if (surface) {
            GdkMonitor *monitor = gdk_display_get_monitor_at_surface(display, surface);
            if (monitor) return g_object_ref(monitor);
        }
        anchor = gtk_window_get_transient_for(anchor);
    }
    return g_list_model_get_item(gdk_display_get_monitors(display), 0);
}

void tio_adaptive_window_clamp_min(GtkWindow *window)
{
    g_return_if_fail(GTK_IS_WINDOW(window));
    gtk_window_set_resizable(window, TRUE);
    /* Clear historical pixel minimums; intrinsic child requests still apply. */
    gtk_widget_set_size_request(GTK_WIDGET(window), -1, -1);
    GdkMonitor *monitor = window_monitor(window);
    if (!monitor) return;
    GdkRectangle bounds;
    gdk_monitor_get_geometry(monitor, &bounds);
    g_object_unref(monitor);
    if (bounds.width <= 0 || bounds.height <= 0) return;
    int min_width, nat_width, min_height, nat_height;
    gtk_widget_measure(GTK_WIDGET(window), GTK_ORIENTATION_HORIZONTAL, -1,
                       &min_width, &nat_width, NULL, NULL);
    int preferred_width, preferred_height;
    gtk_window_get_default_size(window, &preferred_width, &preferred_height);
    int width = MIN(preferred_width > 0 ? MAX(preferred_width, min_width) : nat_width, bounds.width);
    gtk_widget_measure(GTK_WIDGET(window), GTK_ORIENTATION_VERTICAL, width,
                       &min_height, &nat_height, NULL, NULL);
    GtkWidget *child = gtk_window_get_child(window);
    gboolean viewport = child && g_object_get_data(G_OBJECT(child), "tio-adaptive-viewport");
    if (child && (viewport || min_width > bounds.width || min_height > bounds.height)) {
        /* A default size cannot override GTK's intrinsic minimum. Scroll only
         * when necessary, keeping oversized controls intact and reachable. */
        int child_width, child_height;
        gtk_widget_measure(child, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &child_width, NULL, NULL);
        gtk_widget_measure(child, GTK_ORIENTATION_VERTICAL, width, NULL, &child_height, NULL, NULL);
        int horizontal_chrome = MAX(0, nat_width - child_width);
        int vertical_chrome = MAX(0, nat_height - child_height);
        if (!viewport) {
            GtkWidget *scroll = gtk_scrolled_window_new();
            gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                           GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
            g_object_ref(child);
            gtk_window_set_child(window, NULL);
            gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), child);
            g_object_unref(child);
            gtk_window_set_child(window, scroll);
            g_object_set_data(G_OBJECT(scroll), "tio-adaptive-viewport", GINT_TO_POINTER(TRUE));
            child = scroll;
        }
        gtk_scrolled_window_set_max_content_width(GTK_SCROLLED_WINDOW(child),
            MAX(1, bounds.width - horizontal_chrome));
        gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(child),
            MAX(1, bounds.height - vertical_chrome));
        gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(child), TRUE);
        gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(child), TRUE);
    }
    int height = preferred_height > 0 ? MAX(preferred_height, min_height) : nat_height;
    gtk_window_set_default_size(window, MAX(1, width), MAX(1, MIN(height, bounds.height)));
}
