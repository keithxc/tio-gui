/* SPDX-License-Identifier: GPL-3.0-only */
#include "ui_adaptive_bar.h"
#include "ui_adaptive_controls.h"
#include "retro_theme.h"

/* Run in a real desktop session or under Xvfb. All thresholds come from live
 * GTK/Pango measurements, with no assumed theme, font family or DPI. GTK
 * settings/environment belong to the caller, before this process starts. */
enum { GAP = 3, WAIT_MS = 3000 };

static void pump(void)
{
    /* Bound even a continuously ready source, so a regression cannot hang. */
    for (guint i = 0; i < 100 && g_main_context_iteration(NULL, FALSE); ++i) {}
    g_usleep(1000);
}

static void settle(void)
{
    gint64 end = g_get_monotonic_time() + 250 * G_TIME_SPAN_MILLISECOND;
    while (g_get_monotonic_time() < end) pump();
}

#define AWAIT(condition) G_STMT_START { \
    gint64 end_ = g_get_monotonic_time() + WAIT_MS * G_TIME_SPAN_MILLISECOND; \
    while (!(condition) && g_get_monotonic_time() < end_) pump(); \
    g_assert_true(condition); \
} G_STMT_END

static int natural_width(GtkWidget *widget)
{
    int width = 0;
    gtk_widget_measure(widget, GTK_ORIENTATION_HORIZONTAL, -1,
                       NULL, &width, NULL, NULL);
    return width;
}

static GtkWidget *window_for(GtkWidget *child, int width)
{
    GtkWidget *window = gtk_window_new();
    g_object_ref_sink(window);
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_child(GTK_WINDOW(window), child);
    gtk_window_set_default_size(GTK_WINDOW(window), width, 240);
    gtk_window_present(GTK_WINDOW(window));
    AWAIT(gtk_widget_get_mapped(child));
    settle();
    return window;
}

static void close_window(GtkWidget *window)
{
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    settle();
}

static void resize_window(GtkWidget *window, int width)
{
    gtk_window_set_default_size(GTK_WINDOW(window), width, 240);
    gtk_widget_queue_resize(window);
    settle();
#ifdef _WIN32
    /* GTK 4.24's Win32 backend ignores default-size updates on an already-mapped
     * undecorated window; re-present so both shrink and grow apply cleanly. */
    if (gtk_widget_get_width(window) != width) {
        gtk_widget_set_visible(window, FALSE);
        settle();
        gtk_window_set_default_size(GTK_WINDOW(window), width, 240);
        gtk_window_present(GTK_WINDOW(window));
        AWAIT(gtk_widget_get_mapped(window));
        settle();
    }
#endif
    /* A window silently growing to its content minimum is not a successful
     * narrow layout. Check the real allocation, not only the default size. */
    AWAIT(gtk_widget_get_width(window) <= width);
}

static gboolean in_popup(GtkWidget *widget)
{
    return gtk_widget_get_ancestor(widget, GTK_TYPE_POPOVER) != NULL;
}

static GtkWidget *find_type(GtkWidget *root, GType type)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(root, type)) return root;
    for (GtkWidget *child = gtk_widget_get_first_child(root); child;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_type(child, type);
        if (found) return found;
    }
    return NULL;
}

static GtkWidget *find_label(GtkWidget *root, const char *text)
{
    if (!gtk_widget_get_visible(root) || !gtk_widget_get_child_visible(root)
        || GTK_IS_POPOVER(root)) return NULL;
    if (GTK_IS_STACK(root)) {
        GtkWidget *child = gtk_stack_get_visible_child(GTK_STACK(root));
        return child ? find_label(child, text) : NULL;
    }
    if (GTK_IS_LABEL(root) && g_strcmp0(gtk_label_get_text(GTK_LABEL(root)), text) == 0)
        return root;
    for (GtkWidget *child = gtk_widget_get_first_child(root); child;
         child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_label(child, text);
        if (found) return found;
    }
    return NULL;
}

static gboolean label_is_full(GtkWidget *widget)
{
    g_assert_true(GTK_IS_LABEL(widget));
    PangoLayout *layout = gtk_label_get_layout(GTK_LABEL(widget));
    int width, height;
    pango_layout_get_pixel_size(layout, &width, &height);
    return !pango_layout_is_ellipsized(layout)
        && pango_layout_get_unknown_glyphs_count(layout) == 0
        && gtk_widget_get_width(widget) >= width
        && gtk_widget_get_height(widget) >= height;
}

static void assert_full_control(GtkWidget *widget, const char *text)
{
    g_assert_true(gtk_widget_get_mapped(widget));
    g_assert_cmpint(gtk_widget_get_allocated_width(widget), >=, natural_width(widget));
    GtkWidget *label = find_label(widget, text);
    g_assert_nonnull(label);
    g_assert_cmpint(gtk_label_get_ellipsize(GTK_LABEL(label)), ==, PANGO_ELLIPSIZE_NONE);
    g_assert_true(label_is_full(label));
}

static void font_requirements(void)
{
    GtkWidget *label = g_object_ref_sink(gtk_label_new(
        "English gy W — 中文傳送回記錄設定短選項測試新"));
    PangoLayout *layout = gtk_label_get_layout(GTK_LABEL(label));
    int missing = pango_layout_get_unknown_glyphs_count(layout);
    if (missing)
        g_error("Font requirement failed: English and CJK glyph coverage is required (%d missing glyphs)", missing);
    g_object_unref(label);
}

typedef struct { guint clicks, toggles; } Signals;

static void clicked(GtkButton *button, gpointer data)
{
    (void)button;
    ++((Signals *)data)->clicks;
}

static void toggled(GtkToggleButton *button, gpointer data)
{
    (void)button;
    ++((Signals *)data)->toggles;
}

static void activate(GtkWidget *widget, Signals *signals)
{
    guint clicks = signals->clicks;
    g_assert_true(gtk_widget_get_mapped(widget));
    g_assert_true(gtk_widget_activate(widget));
    AWAIT(signals->clicks == clicks + 1);
}

/* Keep captions[0] + overflow trigger wider than Win32 SM_CXMINTRACK (~136px)
 * so narrow-width allocation checks are not clamped by the OS window frame. */
static const char *const captions[] = {
    "Send options 傳送設定", "Echo 回送", "Record 記錄", "Options 設定"
};

static void overflow_round_trip(void)
{
    GtkWidget *bar = tio_adaptive_bar_new(GAP);
    GtkWidget *items[G_N_ELEMENTS(captions)];
    Signals signals[G_N_ELEMENTS(captions)] = {{0}};
    for (guint i = 0; i < G_N_ELEMENTS(items); ++i) {
        items[i] = i % 2 ? gtk_toggle_button_new_with_label(captions[i])
                        : gtk_button_new_with_label(captions[i]);
        if (i % 2) {
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(items[i]), TRUE);
            g_signal_connect(items[i], "toggled", G_CALLBACK(toggled), &signals[i]);
        }
        g_signal_connect(items[i], "clicked", G_CALLBACK(clicked), &signals[i]);
        tio_adaptive_bar_append(bar, items[i], 100 - (int)i * 10);
    }
    int wide = natural_width(bar) + natural_width(items[0]);
    GtkWidget *window = window_for(bar, wide);
    GtkWidget *menu = find_type(bar, GTK_TYPE_MENU_BUTTON);
    g_assert_nonnull(menu);
    for (guint i = 0; i < G_N_ELEMENTS(items); ++i) {
        g_assert_true(gtk_widget_get_parent(items[i]) == bar);
        assert_full_control(items[i], captions[i]);
    }
    g_assert_false(gtk_widget_get_child_visible(menu));
    activate(items[0], &signals[0]);

    int narrow = natural_width(items[0]) + natural_width(menu) + GAP;
    g_assert_cmpint(narrow, <, natural_width(bar));
    resize_window(window, narrow);
    AWAIT(gtk_widget_get_parent(items[0]) == bar && in_popup(items[3]));
    g_assert_cmpint(gtk_widget_get_width(bar), <=, narrow);
    assert_full_control(items[0], captions[0]);
    for (guint i = 1; i < G_N_ELEMENTS(items); ++i) g_assert_true(in_popup(items[i]));
    g_assert_true(gtk_widget_get_child_visible(menu));
    gtk_menu_button_popup(GTK_MENU_BUTTON(menu));
    AWAIT(gtk_widget_get_mapped(items[3]));
    settle();
    for (guint i = 1; i < G_N_ELEMENTS(items); ++i) assert_full_control(items[i], captions[i]);
    activate(items[2], &signals[2]);
    activate(items[3], &signals[3]);
    g_assert_false(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(items[3])));
    g_assert_cmpuint(signals[3].toggles, ==, 1);
    gtk_menu_button_popdown(GTK_MENU_BUTTON(menu));

    /* Visibility belongs to the original widget, including while the popup
     * is closed. Hiding every overflow item must remove the trigger. */
    for (guint i = 1; i < G_N_ELEMENTS(items); ++i) gtk_widget_set_visible(items[i], FALSE);
    AWAIT(!gtk_widget_get_child_visible(menu));
    settle();
    for (guint i = 1; i < G_N_ELEMENTS(items); ++i) {
        g_assert_false(gtk_widget_get_visible(items[i]));
        g_assert_false(gtk_widget_get_mapped(items[i]));
    }
    resize_window(window, wide);
    gtk_widget_set_visible(items[0], FALSE);
    gtk_widget_set_visible(items[3], TRUE);
    AWAIT(gtk_widget_get_parent(items[3]) == bar && gtk_widget_get_mapped(items[3]));
    g_assert_false(gtk_widget_get_child_visible(menu));
    g_assert_false(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(items[3])));
    for (guint i = 0; i < G_N_ELEMENTS(items); ++i) gtk_widget_set_visible(items[i], TRUE);
    resize_window(window, narrow);
    AWAIT(in_popup(items[3]) && gtk_widget_get_child_visible(menu));

    resize_window(window, wide);
    AWAIT(gtk_widget_get_parent(items[3]) == bar);
    for (guint i = 0; i < G_N_ELEMENTS(items); ++i) {
        g_assert_true(gtk_widget_get_parent(items[i]) == bar);
        assert_full_control(items[i], captions[i]);
    }
    g_assert_true(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(items[1])));
    g_assert_cmpuint(signals[1].toggles, ==, 0);
    g_assert_false(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(items[3])));
    g_assert_cmpuint(signals[3].toggles, ==, 1);
    activate(items[2], &signals[2]);
    activate(items[3], &signals[3]);
    g_assert_true(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(items[3])));
    g_assert_cmpuint(signals[2].clicks, ==, 2);
    g_assert_cmpuint(signals[3].clicks, ==, 2);
    g_assert_cmpuint(signals[3].toggles, ==, 2);
    g_assert_false(gtk_widget_get_child_visible(menu));
    close_window(window);
}

/* A label-local Pango font change exercises live request invalidation without
 * changing process-global GtkSettings once GTK has started its workers. */
static void scale_label(GtkWidget *label, double scale)
{
    g_assert_true(GTK_IS_LABEL(label));
    PangoAttrList *attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_scale_new(scale));
    gtk_label_set_attributes(GTK_LABEL(label), attrs);
    pango_attr_list_unref(attrs);
}

static void runtime_font(void)
{
    GtkWidget *bar = tio_adaptive_bar_new(GAP);
    GtkWidget *first = gtk_button_new_with_label(captions[0]);
    GtkWidget *last = gtk_toggle_button_new_with_label(captions[3]);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(last), TRUE);
    tio_adaptive_bar_append(bar, first, 100);
    tio_adaptive_bar_append(bar, last, 10);
    int original = natural_width(last);
    int wide = natural_width(bar) + original / 2;
    GtkWidget *window = window_for(bar, wide);
    g_assert_true(gtk_widget_get_parent(last) == bar);
    GtkWidget *label = find_label(last, captions[3]);
    scale_label(label, 3.0);
    AWAIT(natural_width(last) > original);
    g_assert_cmpint(natural_width(bar), >, wide);
    AWAIT(in_popup(last));
    g_assert_cmpint(gtk_widget_get_width(window), <=, wide);
    GtkWidget *menu = find_type(bar, GTK_TYPE_MENU_BUTTON);
    g_assert_nonnull(menu);
    gtk_menu_button_popup(GTK_MENU_BUTTON(menu));
    AWAIT(gtk_widget_get_mapped(last));
    settle();
    assert_full_control(last, captions[3]);
    gtk_menu_button_popdown(GTK_MENU_BUTTON(menu));
    settle();
    /* Shrinking a control in the closed popover must bring it back too. */
    scale_label(label, 1.0);
    AWAIT(natural_width(last) == original && gtk_widget_get_parent(last) == bar);
    settle();
    assert_full_control(last, captions[3]);
    g_assert_true(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(last)));
    close_window(window);
}

static int selection_width(GtkDropDown *dropdown, guint selected, const char *text)
{
    gtk_drop_down_set_selected(dropdown, selected);
    settle();
    g_assert_cmpuint(gtk_drop_down_get_selected(dropdown), ==, selected);
    assert_full_control(GTK_WIDGET(dropdown), text);
    return gtk_widget_get_width(GTK_WIDGET(dropdown));
}

static void dropdown_models(void)
{
    const char *const initial[] = {"短", "English 中文 option", NULL};
    const char *const replacement[] = {"New 新", "Replacement English 中文 option", NULL};
    const char *long_text = "Much longer English 中文 option for runtime model mutation";
    GtkWidget *widget = gtk_drop_down_new_from_strings(initial);
    GtkDropDown *dropdown = GTK_DROP_DOWN(widget);
    tio_adaptive_dropdown_configure(dropdown, FALSE);
    gtk_widget_set_halign(widget, GTK_ALIGN_START);
    GtkWidget *window = window_for(widget, natural_width(widget) * 2);
    GtkStringList *model = GTK_STRING_LIST(g_object_ref(gtk_drop_down_get_model(dropdown)));
    int baseline = selection_width(dropdown, 0, initial[0]);
    g_assert_cmpint(selection_width(dropdown, 1, initial[1]), ==, baseline);

    /* Mutate while the short item is selected: measuring only selection must
     * fail before the long item is ever selected. Remove it and require shrink. */
    selection_width(dropdown, 0, initial[0]);
    gtk_string_list_append(model, long_text);
    AWAIT(gtk_widget_get_width(widget) > baseline);
    int grown = selection_width(dropdown, 0, initial[0]);
    g_assert_cmpint(selection_width(dropdown, 2, long_text), ==, grown);
    selection_width(dropdown, 0, initial[0]);
    gtk_string_list_remove(model, 2);
    AWAIT(gtk_widget_get_width(widget) == baseline);

    GtkStringList *other = gtk_string_list_new(replacement);
    gtk_drop_down_set_model(dropdown, G_LIST_MODEL(other));
    AWAIT(gtk_widget_get_width(widget) > baseline);
    int replaced = selection_width(dropdown, 0, replacement[0]);
    g_assert_cmpint(selection_width(dropdown, 1, replacement[1]), ==, replaced);
    selection_width(dropdown, 0, replacement[0]);
    gtk_string_list_append(other, long_text);
    AWAIT(gtk_widget_get_width(widget) > replaced);
    grown = selection_width(dropdown, 0, replacement[0]);
    g_assert_cmpint(selection_width(dropdown, 2, long_text), ==, grown);
    gtk_drop_down_set_model(dropdown, G_LIST_MODEL(model));
    AWAIT(gtk_widget_get_width(widget) == baseline);
    /* A detached model must no longer influence the control. */
    gtk_string_list_append(other, "Detached model must have no effect 中文");
    g_assert_cmpint(selection_width(dropdown, 0, initial[0]), ==, baseline);
    g_assert_cmpint(selection_width(dropdown, 1, initial[1]), ==, baseline);

    selection_width(dropdown, 0, initial[0]);
    GtkWidget *label = find_label(widget, initial[0]);
    scale_label(label, 2.0);
    AWAIT(gtk_widget_get_width(widget) > baseline);
    settle();
    assert_full_control(widget, initial[0]);
    scale_label(label, 1.0);
    AWAIT(gtk_widget_get_width(widget) == baseline);
    g_object_unref(other);
    g_object_unref(model);
    close_window(window);
}

static void live_metrics_and_path(void)
{
    tio_retro_install_css();
    GtkSettings *settings = gtk_settings_get_default();
    g_autofree char *initial_font = NULL;
    g_object_get(settings, "gtk-font-name", &initial_font, NULL);
    g_object_set(settings, "gtk-font-name", "Sans 10", NULL);
    const char *values[] = {"/dev/serial/by-id/usb-instrument-with-a-very-long-name-and-a-serial-number", NULL};
    GtkWidget *dropdown = gtk_drop_down_new_from_strings(values);
    tio_adaptive_dropdown_configure(GTK_DROP_DOWN(dropdown), TRUE);
    gtk_widget_set_halign(dropdown, GTK_ALIGN_START);
    gtk_widget_set_valign(dropdown, GTK_ALIGN_CENTER);
    GtkWidget *window = window_for(dropdown, 380);
    GtkWidget *label = find_label(dropdown, values[0]);
    g_assert_nonnull(label);
    g_assert_cmpstr(gtk_widget_get_tooltip_text(label), ==, values[0]);
    g_assert_true(pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(label))));
    TioUiAdaptiveMetrics small = tio_ui_adaptive_metrics_measure(label);
    int small_height = gtk_widget_get_allocated_height(dropdown);
    g_object_set(settings, "gtk-font-name", "Sans 24", NULL);
    AWAIT(tio_ui_adaptive_metrics_measure(label).line_h > small.line_h);
    AWAIT(gtk_widget_get_allocated_height(dropdown) > small_height);
    g_assert_true(gtk_widget_has_css_class(dropdown, "tio-path-dropdown"));
    tio_adaptive_dropdown_configure(GTK_DROP_DOWN(dropdown), FALSE);
    AWAIT(!pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(label))));
    g_assert_false(gtk_widget_has_css_class(dropdown, "tio-path-dropdown"));
    close_window(window);
    g_object_set(settings, "gtk-font-name", initial_font, NULL);
}

static void clipping_negative_control(void)
{
    /* Prove the visible-text oracle rejects a deterministic regression, even
     * on a theme where a fixed guessed pixel width would accidentally fit. */
    const char *text = "English 中文 must remain fully visible";
    GtkWidget *label = gtk_label_new(text);
    GtkWidget *window = window_for(label, natural_width(label));
    g_assert_true(label_is_full(label));
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 1);
    gtk_widget_set_halign(label, GTK_ALIGN_START);
    AWAIT(pango_layout_is_ellipsized(gtk_label_get_layout(GTK_LABEL(label))));
    g_assert_false(label_is_full(label));
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_NONE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), -1);
    AWAIT(label_is_full(label));
    close_window(window);
}

static void button_breathing_room(void)
{
    tio_retro_install_css();
    GtkSettings *settings = gtk_settings_get_default();
    g_autofree char *initial_font = NULL;
    g_object_get(settings, "gtk-font-name", &initial_font, NULL);
    g_object_set(settings, "gtk-font-name", "Sans 13", NULL);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *bar = tio_adaptive_bar_new(6);
    gtk_widget_add_css_class(bar, "tio-panel-strip");
    GtkWidget *strip_btn = gtk_button_new_with_label("Disconnect 断开");
    GtkWidget *card_btn = gtk_button_new_with_label("Save 保存");
    gtk_widget_set_halign(card_btn, GTK_ALIGN_START);
    tio_adaptive_bar_append(bar, strip_btn, 100);
    gtk_box_append(GTK_BOX(root), bar);
    gtk_box_append(GTK_BOX(root), card_btn);
    GtkWidget *window = window_for(root, 480);
    GtkWidget *buttons[] = {strip_btn, card_btn};
    const char *texts[] = {"Disconnect 断开", "Save 保存"};
    for (guint i = 0; i < G_N_ELEMENTS(buttons); ++i) {
        GtkWidget *label = find_label(buttons[i], texts[i]);
        g_assert_nonnull(label);
        graphene_rect_t bounds;
        g_assert_true(gtk_widget_compute_bounds(buttons[i], window, &bounds));
        PangoRectangle ink;
        pango_layout_get_pixel_extents(gtk_label_get_layout(GTK_LABEL(label)), &ink, NULL);
        g_assert_cmpfloat(bounds.size.height, >=, (float)(ink.height + 10));
        g_assert_cmpfloat(bounds.size.width, >=, (float)(ink.width + 20));
    }
    close_window(window);
    g_object_set(settings, "gtk-font-name", initial_font, NULL);
}

int main(int argc, char **argv)
{
    if (!gtk_init_check()) {
        g_printerr("SKIP: GTK display unavailable\n");
        return 77;
    }
    if (!g_list_model_get_n_items(gdk_display_get_monitors(gdk_display_get_default()))) {
        g_printerr("SKIP: no usable GTK monitor\n");
        return 77;
    }
    g_test_init(&argc, &argv, NULL);
    font_requirements();
    g_test_add_func("/adaptive/overflow-round-trip", overflow_round_trip);
    g_test_add_func("/adaptive/runtime-pango-font", runtime_font);
    g_test_add_func("/adaptive/dropdown-models", dropdown_models);
    g_test_add_func("/adaptive/live-metrics-and-path", live_metrics_and_path);
    g_test_add_func("/adaptive/button-breathing-room", button_breathing_room);
    g_test_add_func("/adaptive/clipping-negative-control", clipping_negative_control);
    return g_test_run();
}
