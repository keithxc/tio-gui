/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "../src/desktop_internal.h"
#include "../src/workspace_scroll.h"
#include "../src/window_chrome.h"

static void settle(void)
{
    gint64 until = g_get_monotonic_time() + 500000;
    while (g_get_monotonic_time() < until) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
}

typedef struct {
    GtkAdjustment *adjustment;
    guint samples, reversals;
    double previous;
    guint moving;
    double max_step;
} ScrollMotion;

static void sample_scroll_frame(GdkFrameClock *clock, gpointer data)
{
    (void)clock;
    ScrollMotion *motion = data;
    double current = gtk_adjustment_get_value(motion->adjustment);
    if (motion->samples && current < motion->previous - 0.5) ++motion->reversals;
    double step = current - motion->previous;
    if (motion->samples && step > 0.05) { ++motion->moving; motion->max_step = MAX(motion->max_step, step); }
    motion->previous = current;
    ++motion->samples;
}

/* Final position checks miss a transient backward jump between input chunks. */
static void check_fragmented_follow(TioTab *tab, GtkWidget *window)
{
    ScrollMotion motion = {.adjustment = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tab->highlight_view))};
    GdkFrameClock *clock = gtk_widget_get_frame_clock(window);
    gulong handler = g_signal_connect(clock, "after-paint", G_CALLBACK(sample_scroll_frame), &motion);
    const char *line = "[17:00:00.123] INFO status=ready temp=24.0 voltage=3.3\r\n";
    for (guint repeat = 0; repeat < 20; ++repeat) {
        for (gsize offset = 0; offset < strlen(line); offset += 3) {
            gsize length = MIN((gsize)3, strlen(line) - offset);
            update_highlight_display(tab, (const guint8 *)line + offset, length);
            gint64 until = g_get_monotonic_time() + 8000;
            do { g_main_context_iteration(NULL, FALSE); g_usleep(500); } while (g_get_monotonic_time() < until);
        }
    }
    settle();
    g_signal_handler_disconnect(clock, handler);
    g_print("Fragmented follow: %u painted frames, %u backward jumps\n", motion.samples, motion.reversals);
    g_assert_cmpuint(motion.samples, >, 20);
    g_assert_cmpuint(motion.reversals, ==, 0);
}

static void check_smooth_line(TioTab *tab, GtkWidget *window)
{
    GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tab->highlight_view));
    double before = gtk_adjustment_get_value(a);
    ScrollMotion motion = {.adjustment = a, .samples = 1, .previous = before};
    GdkFrameClock *clock = gtk_widget_get_frame_clock(window);
    gulong handler = g_signal_connect(clock, "after-paint", G_CALLBACK(sample_scroll_frame), &motion);
    update_highlight_display(tab, (const guint8 *)"INFO smooth\n", 12);
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(a), before, 0.01);
    settle();
    g_signal_handler_disconnect(clock, handler);
    double travel = gtk_adjustment_get_value(a) - before;
    g_assert_cmpfloat(travel, >, 5);
    g_assert_cmpuint(motion.moving, >=, 4);
    g_assert_cmpfloat(motion.max_step, <, travel * 0.7);
    g_assert_cmpuint(motion.reversals, ==, 0);
    g_assert_cmpuint(tab->highlight_scroll_tick, ==, 0);
    g_print("Smooth line: %.1f px, %u moving frames, largest step %.2f px\n", travel, motion.moving, motion.max_step);
    update_highlight_display(tab, (const guint8 *)"INFO pause\n", 11);
    gint64 deadline = g_get_monotonic_time() + 100000;
    while (!tab->highlight_scroll_tick && g_get_monotonic_time() < deadline)
        g_main_context_iteration(NULL, FALSE);
    g_assert_cmpuint(tab->highlight_scroll_tick, !=, 0);
    guint active_tick = tab->highlight_scroll_tick;
    update_highlight_display(tab, (const guint8 *)"INFO retarget\n", 14);
    g_assert_cmpuint(tab->highlight_scroll_tick, ==, active_tick);
    on_highlight_wheel(NULL, 0, -1, tab);
    g_assert_cmpuint(tab->highlight_scroll_tick, ==, 0);
    double paused = gtk_adjustment_get_value(a);
    settle();
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(a), paused, 0.01);
    on_scroll_bottom_clicked(NULL, tab);
    settle();
}

static void check_input_cursor(TioTab *tab, GtkWidget *window)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(tab->highlight_view);
    gtk_widget_grab_focus(GTK_WIDGET(tab->highlight_view));
    tab->highlight_cursor_on = TRUE;
    update_highlight_cursor(tab);
    g_assert_false(gtk_text_view_get_editable(tab->highlight_view));
    g_assert_true(gtk_text_view_get_cursor_visible(tab->highlight_view));
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(buffer, &cursor, gtk_text_buffer_get_insert(buffer));
    g_assert_cmpint(gtk_text_iter_get_offset(&cursor), ==, 6);
    /* The real timeout changes visibility without changing any log bytes. */
    gint64 deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    while (gtk_text_view_get_cursor_visible(tab->highlight_view) &&
           g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_false(gtk_text_view_get_cursor_visible(tab->highlight_view));
    g_assert_cmpint(gtk_text_buffer_get_char_count(buffer), ==, 6);
    tab->highlight_cursor_on = TRUE;
    update_highlight_display(tab, (const guint8 *)"\b\b", 2);
    gtk_text_buffer_get_iter_at_mark(buffer, &cursor, gtk_text_buffer_get_insert(buffer));
    g_assert_cmpint(gtk_text_iter_get_offset(&cursor), ==, 4);
    update_highlight_display(tab, (const guint8 *)"\x1b[?25l", 6);
    g_assert_false(gtk_text_view_get_cursor_visible(tab->highlight_view));
    update_highlight_display(tab, (const guint8 *)"\x1b[?25h", 6);
    g_assert_true(gtk_text_view_get_cursor_visible(tab->highlight_view));
    GtkTextIter start, end;
    gtk_text_buffer_get_start_iter(buffer, &start);
    gtk_text_buffer_get_iter_at_offset(buffer, &end, 3);
    gtk_text_buffer_select_range(buffer, &start, &end);
    tab->highlight_cursor_on = TRUE;
    update_highlight_cursor(tab);
    g_assert_false(gtk_text_view_get_cursor_visible(tab->highlight_view));
    g_assert_true(gtk_text_buffer_get_selection_bounds(buffer, &start, &end));
    g_assert_cmpint(gtk_text_iter_get_offset(&end), ==, 3);
    gtk_text_buffer_place_cursor(buffer, &end);
    tab->highlight_follow = TRUE;
    update_highlight_cursor(tab);
    g_assert_true(gtk_text_view_get_cursor_visible(tab->highlight_view));
    gtk_window_set_focus(GTK_WINDOW(window), NULL);
    g_assert_false(gtk_text_view_get_cursor_visible(tab->highlight_view));
    gtk_widget_grab_focus(GTK_WIDGET(tab->highlight_view));
    g_assert_true(gtk_text_view_get_cursor_visible(tab->highlight_view));
    g_print("Input cursor: timed blink, remote position/visibility, focus and selection passed.\n");
}

typedef struct {
    TioTab *tab;
    gint64 previous, worst_gap;
    guint ticks;
} FloodHeartbeat;

static gboolean flood_heartbeat(gpointer data)
{
    FloodHeartbeat *beat = data;
    gint64 now = g_get_monotonic_time();
    beat->worst_gap = MAX(beat->worst_gap, now - beat->previous);
    beat->previous = now;
    ++beat->ticks;
    /* Exercise clear while reads are still arriving, without disconnecting. */
    if (beat->ticks == 5) tio_highlighter_clear(beat->tab->highlighter);
    return G_SOURCE_CONTINUE;
}

static void check_continuous_stream(TioTab *tab)
{
    g_autoptr(GString) flood = g_string_new(NULL);
    for (guint i = 0; i < 12000; ++i)
        g_string_append(flood, "[12:34:56.789] INFO temperature=24.5 voltage=3.3 /dev/ttyUSB0 0x1234 ready\n");
    g_autoptr(GInputStream) input = g_memory_input_stream_new_from_data(flood->str, (gssize)flood->len, NULL);
    g_autoptr(GOutputStream) output = g_memory_output_stream_new_resizable();
    TioRawTap *tap = g_new0(TioRawTap, 1);
    tap->reference_count = 1;
    tap->tab = tab;
    /* The raw reader only uses GIOStream; memory input stays continuously ready. */
    tap->connection = (GSocketConnection *)g_simple_io_stream_new(input, output);
    tap->cancellable = g_cancellable_new();
    tab->raw = tap;
    tab->rx_bytes = tab->rx_lines = 0;
    FloodHeartbeat beat = {.tab = tab, .previous = g_get_monotonic_time()};
    guint timer = g_timeout_add(10, flood_heartbeat, &beat);
    raw_tap_read(tap);
    gint64 deadline = g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND;
    while (tab->raw && g_get_monotonic_time() < deadline)
        g_main_context_iteration(NULL, TRUE);
    g_source_remove(timer);
    g_assert_null(tab->raw);
    g_assert_cmpuint(tab->rx_bytes, ==, flood->len);
    g_assert_cmpuint(tab->rx_lines, ==, 12000);
    g_assert_cmpuint(beat.ticks, >=, 5);
    g_print("Continuous stream: %u UI heartbeats, worst gap %.1f ms, all %" G_GUINT64_FORMAT " bytes received\n",
            beat.ticks, beat.worst_gap / 1000.0, tab->rx_bytes);
    g_assert_cmpint(beat.worst_gap, <, 500000);
    settle();
}

/* Shared native/Windows scroll binding regressions. */
static guint controller_count(GtkWidget *widget)
{
    GListModel *model = gtk_widget_observe_controllers(widget);
    guint count = g_list_model_get_n_items(model);
    g_object_unref(model);
    return count;
}
static void check_shared_scroll(void)
{
    GtkScrolledWindow *scroll = GTK_SCROLLED_WINDOW(g_object_ref_sink(gtk_scrolled_window_new()));
    GtkCheckButton *follow = GTK_CHECK_BUTTON(g_object_ref_sink(gtk_check_button_new()));
    GtkAdjustment *first = g_object_ref_sink(gtk_adjustment_new(0, 0, 100, 1, 10, 20));
    gtk_scrolled_window_set_vadjustment(scroll, first);
    gtk_check_button_set_active(follow, TRUE);
    tio_ui_bind_console_scroll(scroll, follow);
    guint count = controller_count(GTK_WIDGET(scroll));
    TioScrollBind *binding = tio_ui_scroll_binding(scroll);
    tio_ui_bind_console_scroll(scroll, follow);
    g_assert_true(binding == tio_ui_scroll_binding(scroll));
    g_assert_cmpuint(controller_count(GTK_WIDGET(scroll)), ==, count);
    GtkGesture *press = g_object_get_data(G_OBJECT(scroll), "tio-scroll-controller");
    g_signal_emit_by_name(press, "pressed", 1, 0.0, 0.0);
    g_assert_true(tio_ui_console_pointer_down(scroll));
    g_signal_emit_by_name(press, "stopped");
    g_assert_true(tio_ui_console_pointer_down(scroll));
    gtk_adjustment_set_value(first, 30);
    g_assert_false(gtk_check_button_get_active(follow));
    g_signal_emit_by_name(press, "released", 1, 0.0, 0.0);
    g_assert_false(tio_ui_console_pointer_down(scroll));
    gtk_adjustment_set_value(first, 80);
    g_assert_true(gtk_check_button_get_active(follow));
    g_signal_emit_by_name(press, "pressed", 1, 0.0, 0.0);
    g_signal_emit_by_name(press, "cancel", NULL);
    g_assert_false(tio_ui_console_pointer_down(scroll));
    g_signal_emit_by_name(press, "pressed", 1, 0.0, 0.0);
    g_signal_emit_by_name(press, "unpaired-release", 0.0, 0.0, GDK_BUTTON_PRIMARY, NULL);
    g_assert_false(tio_ui_console_pointer_down(scroll));
    GtkAdjustment *next = g_object_ref_sink(gtk_adjustment_new(20, 0, 200, 1, 10, 20));
    gtk_scrolled_window_set_vadjustment(scroll, next);
    gtk_check_button_set_active(follow, FALSE);
    gtk_adjustment_set_value(first, 20);
    gtk_adjustment_set_value(first, 80);
    g_assert_false(gtk_check_button_get_active(follow));
    gtk_adjustment_set_value(next, 180);
    g_assert_true(gtk_check_button_get_active(follow));
    g_signal_emit_by_name(press, "pressed", 1, 0.0, 0.0);
    g_signal_emit_by_name(scroll, "unmap");
    g_assert_false(tio_ui_console_pointer_down(scroll));
    GtkWidget *view = gtk_text_view_new();
    gtk_scrolled_window_set_child(scroll, view);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    gtk_text_buffer_set_text(buffer, "keep selection", -1);
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    gtk_text_buffer_select_range(buffer, &start, &end);
    gtk_adjustment_configure(next, 20, 0, 200, 1, 10, 20);
    tio_ui_console_scroll_to_bottom(scroll);
    g_assert_cmpfloat(gtk_adjustment_get_value(next), ==, 20);
    g_assert_true(gtk_text_buffer_get_has_selection(buffer));
    gpointer alive = follow;
    g_object_add_weak_pointer(G_OBJECT(follow), &alive);
    g_object_unref(follow); /* binding owns the control until widget teardown */
    g_assert_nonnull(alive);
    g_object_unref(scroll);
    g_assert_null(alive);
    g_object_unref(first);
    g_object_unref(next);
}

typedef struct { GtkScrolledWindow *scroll; GtkCheckButton *follow; guint calls; } RebindScroll;
static void rebind_during_set(GtkAdjustment *adjustment, gpointer data)
{
    (void)adjustment;
    RebindScroll *r = data;
    ++r->calls;
    tio_ui_bind_console_scroll(r->scroll, r->follow);
}
static void replace_during_set(GtkAdjustment *adjustment, gpointer data)
{
    RebindScroll *r = data;
    ++r->calls;
    /* The old setter remains on the stack as its adjustment is replaced. */
    GtkAdjustment *next = gtk_adjustment_new(25, 0, 200, 1, 10, 20);
    gtk_scrolled_window_set_vadjustment(r->scroll, next);
    tio_ui_console_scroll_to_bottom(r->scroll);
    (void)adjustment;
}
static void check_scroll_rebinding(void)
{
    GtkScrolledWindow *scroll = GTK_SCROLLED_WINDOW(g_object_ref_sink(gtk_scrolled_window_new()));
    GtkCheckButton *first = GTK_CHECK_BUTTON(g_object_ref_sink(gtk_check_button_new()));
    GtkCheckButton *next = GTK_CHECK_BUTTON(g_object_ref_sink(gtk_check_button_new()));
    GtkAdjustment *a = g_object_ref_sink(gtk_adjustment_new(10, 0, 100, 1, 10, 20));
    gtk_scrolled_window_set_vadjustment(scroll, a);
    tio_ui_bind_console_scroll(scroll, first);
    guint count = controller_count(GTK_WIDGET(scroll));
    RebindScroll rebind = {scroll, next, 0};
    gulong id = g_signal_connect(a, "value-changed", G_CALLBACK(rebind_during_set), &rebind);
    tio_ui_console_scroll_to_bottom(scroll);
    g_signal_handler_disconnect(a, id);
    g_assert_cmpuint(rebind.calls, ==, 1);
    g_assert_true(tio_ui_scroll_binding(scroll)->follow == next);
    g_assert_false(tio_ui_scroll_binding(scroll)->scrolling);
    g_assert_cmpuint(controller_count(GTK_WIDGET(scroll)), ==, count);
    gtk_adjustment_set_value(a, 30);
    tio_ui_console_scroll_to_bottom(scroll);
    g_assert_cmpfloat(gtk_adjustment_get_value(a), ==, 80);
    gtk_adjustment_set_value(a, 30);
    rebind.calls = 0;
    id = g_signal_connect(a, "value-changed", G_CALLBACK(replace_during_set), &rebind);
    tio_ui_console_scroll_to_bottom(scroll);
    g_signal_handler_disconnect(a, id);
    g_assert_cmpuint(rebind.calls, ==, 1);
    g_assert_false(tio_ui_scroll_binding(scroll)->scrolling);
    GtkAdjustment *replacement = gtk_scrolled_window_get_vadjustment(scroll);
    g_assert_true(replacement != a);
    tio_ui_console_scroll_to_bottom(scroll);
    g_assert_cmpfloat(gtk_adjustment_get_value(replacement), ==, 180);
    g_object_unref(scroll);
    g_object_unref(first);
    g_object_unref(next);
    g_object_unref(a);
}

static void replacement_draw(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{ (void)area; (void)cr; (void)w; (void)h; (void)data; }
static gboolean count_close(GtkWindow *window, gpointer data)
{ (void)window; ++*(guint *)data; return TRUE; }
static void check_chrome_lifetime(void)
{
    GtkWindow *first = GTK_WINDOW(gtk_window_new());
    GtkWindow *next = GTK_WINDOW(gtk_window_new());
    GtkWidget *root = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *notebook = gtk_notebook_new();
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), gtk_label_new("content"), gtk_label_new("tab"));
    gtk_box_append(GTK_BOX(root), actions);
    tio_ui_attach_unified_chrome(first, root, notebook, actions);
    GtkWidget *header = tio_chrome_find_header(notebook);
    g_assert_nonnull(header);
    gpointer state = g_object_get_data(G_OBJECT(header), "tio-header-drag");
    guint count = controller_count(header);
    GtkWidget *lights = gtk_widget_get_first_child(actions);
    tio_ui_attach_unified_chrome(first, root, notebook, actions);
    g_assert_true(lights == gtk_widget_get_first_child(actions));
    g_assert_null(gtk_widget_get_next_sibling(lights));
    g_assert_true(state == g_object_get_data(G_OBJECT(header), "tio-header-drag"));
    g_assert_cmpuint(controller_count(header), ==, count);
    /* Use the drawn controls on every platform, independently of AppKit. */
    GtkWidget *drawn = tio_ui_traffic_lights_new(first);
    gtk_box_append(GTK_BOX(actions), drawn);
    gtk_window_set_child(first, root);
    g_assert_true(tio_chrome_window(header) == first);
    gtk_window_set_child(first, NULL);
    gtk_window_set_child(next, root);
    tio_ui_attach_unified_chrome(next, root, notebook, actions);
    g_assert_true(lights == gtk_widget_get_first_child(actions));
    g_assert_cmpuint(controller_count(header), ==, count);
    gtk_window_destroy(first);
    g_assert_true(tio_chrome_window(header) == next);
    g_assert_true(tio_chrome_window(drawn) == next);
    TioTrafficLights *tl = g_object_get_data(G_OBJECT(drawn), "tio-traffic-state");
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(drawn), replacement_draw, NULL, NULL);
    /* Replacing drawing does not retire controller-owned widget state. */
    g_assert_true(tl == g_object_get_data(G_OBJECT(drawn), "tio-traffic-state"));
    tio_tl_enter(NULL, 0, 0, drawn);
    g_assert_true(tl->hovered);
    tio_tl_cancel(NULL, NULL, drawn);
    g_assert_false(tl->hovered);
    g_assert_cmpint(tl->pressed_idx, ==, -1);
    guint closes = 0;
    g_signal_connect(next, "close-request", G_CALLBACK(count_close), &closes);
    gtk_window_present(next);
    settle();
    tl->pressed_idx = 0;
    tio_tl_released(NULL, 1, 12, gtk_widget_get_height(drawn) * 0.5, drawn);
    g_assert_cmpuint(closes, ==, 1);
    /* Keep a controller alive after its widget: object-scoped handlers retire. */
    TioHeaderDrag *hd = state;
    GtkGesture *drag = g_object_ref(hd->drag);
    gtk_window_destroy(next);
    g_object_unref(root);
    g_assert_false(g_signal_has_handler_pending(drag, g_signal_lookup("drag-begin", GTK_TYPE_GESTURE_DRAG), 0, TRUE));
    g_object_unref(drag);
    g_print("Shared scroll ownership/rebinding and chrome attachment/lifetime passed.\n");
}

int main(void)
{
    gtk_init();
    check_shared_scroll();
    check_scroll_rebinding();
    check_chrome_lifetime();
    TioTab tab = {0};
    tab.highlight_follow = TRUE;
    tab.highlight_toggle = GTK_CHECK_BUTTON(gtk_check_button_new());
    g_object_ref_sink(tab.highlight_toggle);
    gtk_check_button_set_active(tab.highlight_toggle, TRUE);
    tab.scroll_bottom_button = GTK_BUTTON(gtk_button_new());
    g_object_ref_sink(tab.scroll_bottom_button);
    tab.highlight_view = GTK_TEXT_VIEW(gtk_text_view_new());
    gtk_text_view_set_editable(tab.highlight_view, FALSE);
    gtk_text_view_set_monospace(tab.highlight_view, TRUE);
    gtk_text_view_set_wrap_mode(tab.highlight_view, GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_top_margin(tab.highlight_view, 6);
    gtk_text_view_set_bottom_margin(tab.highlight_view, 9);
    g_signal_connect(tab.highlight_view, "unmap", G_CALLBACK(on_highlight_unmap), &tab);
    g_signal_connect(tab.highlight_view, "map", G_CALLBACK(on_highlight_map), &tab);
    g_signal_connect(tab.highlight_view, "notify::has-focus", G_CALLBACK(on_highlight_focus_changed), &tab);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(tab.highlight_view);
    tab.highlighter = tio_highlighter_new(buffer);
    GtkWidget *window = gtk_window_new();
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(tab.highlight_view));
    gtk_window_set_child(GTK_WINDOW(window), scroll);
    gtk_window_set_default_size(GTK_WINDOW(window), 500, 300);
    GtkAdjustment *adjustment = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tab.highlight_view));
    g_signal_connect(adjustment, "value-changed", G_CALLBACK(on_highlight_scrolled), &tab);
    g_signal_connect(adjustment, "changed", G_CALLBACK(on_highlight_content_changed), &tab);
    g_signal_connect(buffer, "notify::has-selection", G_CALLBACK(on_highlight_selection_changed), &tab);
    gtk_window_present(GTK_WINDOW(window));
    for (int i = 0; i < 200; ++i) {
        tio_highlighter_feed(tab.highlighter, (const guint8 *)"INFO log line\n", 14);
    }
    settle();
    g_assert_true(tab.highlight_follow);
    g_assert_cmpfloat(gtk_adjustment_get_value(adjustment), >, 0);
    /* Interactive prompts grow as more bytes arrive;
       wrapped bursts force GtkTextView to validate its layout over frames. */
    for (int i = 0; i < 20; ++i) {
        const char *burst = "root@board:~# df -h\nFilesystem Size Used Available Use% Mounted on\n"
                            "/dev/root 128M 64M 64M 50% /\n"
                            "tmpfs 512M 0 512M 0% /tmp\nroot@board:~# ";
        tio_highlighter_feed(tab.highlighter, (const guint8 *)burst, strlen(burst));
        settle();
        g_assert_true(tab.highlight_follow);
        g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(adjustment),
            gtk_adjustment_get_upper(adjustment) - gtk_adjustment_get_page_size(adjustment), 0.5);
    }
    check_smooth_line(&tab, window);
    check_fragmented_follow(&tab, window);
    GString *flood = g_string_new(NULL);
    for (int i = 0; i < 200; ++i) g_string_append(flood, "INFO flood\n");
    update_highlight_display(&tab, (const guint8 *)flood->str, flood->len);
    g_string_free(flood, TRUE);
    settle();
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(adjustment),
        gtk_adjustment_get_upper(adjustment) - gtk_adjustment_get_page_size(adjustment), 0.5);
    g_assert_cmpuint(tab.highlight_scroll_tick, ==, 0);
    update_highlight_display(&tab, (const guint8 *)"INFO hidden\n", 12);
    gtk_widget_set_visible(GTK_WIDGET(tab.highlight_view), FALSE);
    g_assert_cmpuint(tab.highlight_scroll_tick, ==, 0);
    gtk_widget_set_visible(GTK_WIDGET(tab.highlight_view), TRUE);
    settle();
    on_highlight_wheel(NULL, 0, -1, &tab);
    gtk_adjustment_set_value(adjustment, 100);
    g_assert_false(tab.highlight_follow);
    GtkTextIter start, end;
    gtk_text_buffer_get_iter_at_offset(buffer, &start, 85);
    gtk_text_buffer_get_iter_at_offset(buffer, &end, 90);
    gtk_text_buffer_select_range(buffer, &start, &end);
    g_assert_true(gtk_text_buffer_get_has_selection(buffer));
    settle();
    g_assert_true(gtk_text_buffer_get_has_selection(buffer));
    double held = gtk_adjustment_get_value(adjustment);
    for (int i = 0; i < 50; ++i) {
        tio_highlighter_feed(tab.highlighter, (const guint8 *)"WARN new line\n", 14);
    }
    settle();
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(adjustment), held, 0.5);
    g_assert_true(gtk_text_buffer_get_selection_bounds(buffer, &start, &end));
    g_assert_cmpint(gtk_text_iter_get_offset(&start), ==, 85);
    g_assert_cmpint(gtk_text_iter_get_offset(&end), ==, 90);
    gtk_adjustment_set_value(adjustment, gtk_adjustment_get_upper(adjustment) -
                                        gtk_adjustment_get_page_size(adjustment));
    settle();
    g_assert_true(tab.highlight_follow);
    g_assert_false(gtk_text_buffer_get_has_selection(buffer));
    tio_highlighter_feed(tab.highlighter, (const guint8 *)"INFO more\n", 10);
    settle();
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(adjustment),
        gtk_adjustment_get_upper(adjustment) - gtk_adjustment_get_page_size(adjustment), 0.5);
    on_highlight_wheel(NULL, 0, -1, &tab);
    gtk_adjustment_set_value(adjustment, 100);
    g_assert_false(tab.highlight_follow);
    g_assert_false(on_log_return_pressed(NULL, GDK_KEY_Return, 0, 0, &tab));
    settle();
    g_assert_true(tab.highlight_follow);
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(adjustment),
        gtk_adjustment_get_upper(adjustment) - gtk_adjustment_get_page_size(adjustment), 0.5);
    tio_highlighter_clear(tab.highlighter);
    update_highlight_display(&tab, (const guint8 *)"prompt", 6);
    g_assert_cmpint(gtk_text_buffer_get_char_count(buffer), ==, 6);
    check_input_cursor(&tab, window);
    tio_highlighter_clear(tab.highlighter);
    settle();
    g_assert_cmpint(gtk_text_buffer_get_char_count(buffer), ==, 0);
    check_continuous_stream(&tab);
    gtk_window_destroy(GTK_WINDOW(window));
    g_assert_cmpuint(tab.highlight_cursor_timer, ==, 0);
    tio_highlighter_free(tab.highlighter);
    g_object_unref(tab.highlight_toggle);
    g_object_unref(tab.scroll_bottom_button);
    g_print("Follow, pause, selection retention and resume passed.\n");
    return 0;
}
