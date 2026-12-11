/* SPDX-License-Identifier: GPL-3.0-only */
#include "crt_display.h"
#include <string.h>
typedef struct { GtkTextView *source; GtkStack *stack; guint live_calls; gboolean bottom; } Backend;
static const char *tr(const char *id) { return id; }
static gchar *take_snapshot(gpointer data, gint *line)
{
    return tio_crt_display_snapshot_text(((Backend *)data)->source, line);
}
static void live(gpointer data, guint mode, gboolean bottom)
{
    (void)mode; Backend *b = data; ++b->live_calls; b->bottom = bottom;
    gtk_stack_set_visible_child_name(b->stack, "live");
}
static gchar *contents(GtkTextView *view)
{
    GtkTextIter start, end; GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    gtk_text_buffer_get_bounds(buffer, &start, &end); return gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
}
static void freeze_snapshot(void)
{
    GtkWidget *page = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    GtkWidget *controls = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0); gtk_box_append(GTK_BOX(page), controls);
    GtkStack *stack = GTK_STACK(gtk_stack_new()); gtk_box_append(GTK_BOX(page), GTK_WIDGET(stack));
    GtkTextView *source = GTK_TEXT_VIEW(gtk_text_view_new());
    gtk_stack_add_named(stack, GTK_WIDGET(source), "live");
    Backend backend = {source, stack, 0, FALSE};
    TioCrtDisplay *d = tio_crt_display_attach(page, stack, GTK_BOX(controls), tr, take_snapshot, live, &backend);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(source), "original\nviewport", -1);
    tio_crt_display_pause(d, TRUE); GtkTextView *snapshot = tio_crt_display_active_view(d);
    g_assert_nonnull(snapshot); g_assert_true(snapshot != source);
    g_autofree gchar *before = contents(snapshot);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(source), "live terminal keeps changing", -1);
    guint8 bytes[8192]; memset(bytes, 'a', sizeof bytes);
    for (guint i = 0; i < 50; ++i) tio_crt_display_feed(d, TIO_FRAME_RX, bytes, sizeof bytes, 5000+i);
    TioSessionConfig config = {.baud="9600", .data_bits="7", .parity="even", .stop_bits="2"};
    tio_crt_display_tick(d, &config, g_get_monotonic_time());
    g_autofree gchar *after = contents(snapshot); g_assert_cmpstr(before, ==, after);
    g_assert_true(tio_crt_display_paused(d));
    tio_crt_display_pause(d, TRUE); g_assert_cmpuint(backend.live_calls, ==, 0);
    tio_crt_display_pause(d, FALSE); g_assert_true(backend.bottom); g_assert_cmpuint(backend.live_calls, ==, 1);
    g_assert_null(tio_crt_display_active_view(d));
    /* Detach cancels the queued redraw before its page/backend can disappear. */
    tio_crt_display_detach(page); g_assert_null(tio_crt_display_get(page)); g_object_unref(page);
    while (g_main_context_iteration(NULL, FALSE)) {}
}
typedef struct { GtkWidget *page, *controls, *window; Backend backend; TioCrtDisplay *display; } Fixture;
static Fixture fixture(void)
{
    Fixture f = {0};
    f.page = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    f.controls = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0); gtk_box_append(GTK_BOX(f.page), f.controls);
    f.backend.stack = GTK_STACK(gtk_stack_new()); gtk_box_append(GTK_BOX(f.page), GTK_WIDGET(f.backend.stack));
    f.backend.source = GTK_TEXT_VIEW(gtk_text_view_new());
    gtk_stack_add_named(f.backend.stack, GTK_WIDGET(f.backend.source), "live");
    return f;
}
static void attach_fixture(Fixture *f)
{
    f->display = tio_crt_display_attach(f->page, f->backend.stack, GTK_BOX(f->controls),
        tr, take_snapshot, live, &f->backend);
}
static void drain(void) { while (g_main_context_iteration(NULL, FALSE)) {} }
static void dispatch(guint milliseconds)
{
    gint64 until = g_get_monotonic_time() + milliseconds * 1000;
    do { drain(); g_usleep(1000); } while (g_get_monotonic_time() < until);
    drain();
}
static void map_fixture(Fixture *f)
{
    f->window = gtk_window_new(); gtk_window_set_default_size(GTK_WINDOW(f->window), 960, 360);
    gtk_widget_set_vexpand(GTK_WIDGET(f->backend.stack), TRUE);
    gtk_window_set_child(GTK_WINDOW(f->window), f->page); gtk_window_present(GTK_WINDOW(f->window));
    dispatch(150);
}
static void dispose_fixture(Fixture *f)
{
    tio_crt_display_detach(f->page);
    if (f->window) gtk_window_destroy(GTK_WINDOW(f->window));
    g_object_unref(f->page); drain();
}
static GtkWidget *page_scroll(Fixture *f, const char *name)
{
    GtkWidget *page = gtk_stack_get_child_by_name(f->backend.stack, name);
    g_assert_nonnull(page);
    for (GtkWidget *child = gtk_widget_get_first_child(page); child; child = gtk_widget_get_next_sibling(child))
        if (GTK_IS_SCROLLED_WINDOW(child)) return child;
    g_assert_not_reached();
}
static GtkAdjustment *adjustment(Fixture *f)
{
    return gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(page_scroll(f, "display-dual")));
}
static GtkWidget *mapped_scroll(Fixture *f)
{
    GtkWidget *scroll = page_scroll(f, "display-dual");
    GtkWidget *view = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scroll));
    g_assert_true(gtk_widget_get_mapped(view));
    g_assert_cmpint(gtk_widget_get_width(view), >, 700);
    g_assert_cmpint(gtk_widget_get_height(view), >, 100);
    g_assert_cmpfloat(gtk_adjustment_get_page_size(adjustment(f)), >, 100);
    return scroll;
}
static GtkEventController *capture_controller(GtkWidget *widget, GType type, TioCrtDisplay *display)
{
    GtkEventController *found = NULL;
    for (; widget && !found; widget = gtk_widget_get_parent(widget)) {
        GListModel *controllers = gtk_widget_observe_controllers(widget);
        for (guint i = g_list_model_get_n_items(controllers); i > 0; --i) {
            GtkEventController *controller = g_list_model_get_item(controllers, i - 1);
            if (g_type_is_a(G_OBJECT_TYPE(controller), type) &&
                gtk_event_controller_get_propagation_phase(controller) == GTK_PHASE_CAPTURE &&
                g_signal_handler_find(controller, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, display)) {
                found = controller; break;
            }
            g_object_unref(controller);
        }
        g_object_unref(controllers);
    }
    g_assert_nonnull(found); return found;
}
static void drive_scroll(Fixture *f, gboolean bottom)
{
    gboolean handled = FALSE;
    /* Use GTK's native scroll action before applying the resulting position.
     * A bare adjustment write cannot express input when a rebuild clamps to 0. */
    g_signal_emit_by_name(mapped_scroll(f), "scroll-child",
        bottom ? GTK_SCROLL_END : GTK_SCROLL_START, FALSE, &handled);
    GtkAdjustment *a = adjustment(f);
    gtk_adjustment_set_value(a, bottom ? gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a) : 0);
}
static void feed_rows(Fixture *f, guint rows)
{
    guint8 raw[16]; memset(raw, 'A', sizeof raw);
    for (guint i = 0; i < rows; ++i)
        tio_crt_display_feed(f->display, i % 2 ? TIO_FRAME_TX : TIO_FRAME_RX, raw, sizeof raw,
            g_get_monotonic_time());
}
static void assert_bottom(Fixture *f)
{
    GtkTextView *view = tio_crt_display_active_view(f->display);
    GtkAdjustment *a = adjustment(f);
    g_assert_true(gtk_widget_get_mapped(GTK_WIDGET(view)));
    g_assert_cmpint(gtk_widget_get_width(GTK_WIDGET(view)), >, 700);
    g_assert_cmpint(gtk_widget_get_height(GTK_WIDGET(view)), >, 100);
    g_assert_cmpfloat(gtk_adjustment_get_page_size(a), >, 100);
    g_assert_cmpfloat(gtk_adjustment_get_upper(a), >, gtk_adjustment_get_page_size(a));
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(a),
        gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a), 2);
    GdkRectangle visible, end_rect; GtkTextIter end;
    gtk_text_view_get_visible_rect(view, &visible);
    gtk_text_buffer_get_end_iter(gtk_text_view_get_buffer(view), &end);
    gtk_text_view_get_iter_location(view, &end, &end_rect);
    g_assert_cmpint(end_rect.y, >=, visible.y);
    g_assert_cmpint(end_rect.y + end_rect.height, <=, visible.y + visible.height + 2);
}
static void mapped_follow_reading_and_resume(void)
{
    Fixture f = fixture(); attach_fixture(&f); map_fixture(&f);
    feed_rows(&f, 80); tio_crt_display_set_mode(f.display, TIO_DISPLAY_DUAL);
    dispatch(600); assert_bottom(&f);
    feed_rows(&f, 8); dispatch(600); assert_bottom(&f);
    GtkAdjustment *a = adjustment(&f);
    drive_scroll(&f, FALSE); dispatch(100);
    feed_rows(&f, 8); dispatch(600);
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(a), 0, 2);
    /* A selection made while a follow is still pending must cancel it. */
    tio_crt_display_set_mode(f.display, TIO_DISPLAY_HEX);
    GtkTextView *view = tio_crt_display_active_view(f.display);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view); GtkTextIter start, end;
    gtk_text_buffer_get_iter_at_offset(buffer, &start, 4);
    gtk_text_buffer_get_iter_at_offset(buffer, &end, 9);
    gtk_text_buffer_select_range(buffer, &start, &end);
    gtk_adjustment_set_value(a, 0); feed_rows(&f, 8); dispatch(600);
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(a), 0, 2);
    g_assert_true(gtk_text_buffer_get_selection_bounds(buffer, &start, &end));
    g_autofree gchar *selected = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
    g_assert_cmpstr(selected, ==, "41 41");
    tio_crt_display_pause(f.display, TRUE); feed_rows(&f, 80); dispatch(100);
    tio_crt_display_pause(f.display, FALSE); dispatch(600); assert_bottom(&f);
    g_assert_true(gtk_text_buffer_get_selection_bounds(buffer, &start, &end));
    g_autofree gchar *resumed_selection = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
    g_assert_cmpstr(resumed_selection, ==, selected);
    gtk_text_buffer_get_end_iter(buffer, &end); gtk_text_buffer_place_cursor(buffer, &end);
    /* Schedule before mapping, then reveal with a full retained buffer. */
    gtk_widget_set_visible(f.window, FALSE); dispatch(100);
    tio_crt_display_set_mode(f.display, TIO_DISPLAY_DUAL); feed_rows(&f, 80); dispatch(100);
    gtk_window_present(GTK_WINDOW(f.window)); dispatch(600); assert_bottom(&f);
    /* An explicit scroll during the initial pending follow also wins. */
    tio_crt_display_set_mode(f.display, TIO_DISPLAY_HEX);
    drive_scroll(&f, FALSE); feed_rows(&f, 8); dispatch(600);
    g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(a), 0, 2);
    drive_scroll(&f, TRUE); dispatch(600); assert_bottom(&f);
    /* Retained long streams still follow GTK's later lazy layout validation. */
    feed_rows(&f, 4096); dispatch(600); assert_bottom(&f);
    dispose_fixture(&f);
}
static void mapped_native_inputs_pending_follow(void)
{
    Fixture f = fixture(); attach_fixture(&f); map_fixture(&f);
    feed_rows(&f, 80); tio_crt_display_set_mode(f.display, TIO_DISPLAY_DUAL);
    dispatch(600); assert_bottom(&f);
    GtkWidget *scroll = mapped_scroll(&f);
    g_autoptr(GtkEventController) pointer = capture_controller(scroll, GTK_TYPE_GESTURE_CLICK, f.display);
    g_autoptr(GtkEventController) wheel = capture_controller(scroll, GTK_TYPE_EVENT_CONTROLLER_SCROLL, f.display);
    g_autoptr(GtkEventController) key = capture_controller(scroll, GTK_TYPE_EVENT_CONTROLLER_KEY, f.display);
    GtkAdjustment *a = adjustment(&f);
    for (guint input = 0; input < 3; ++input) {
        drive_scroll(&f, FALSE);
        tio_crt_display_set_mode(f.display, input % 2 ? TIO_DISPLAY_DUAL : TIO_DISPLAY_HEX);
        GtkTextView *view = tio_crt_display_active_view(f.display);
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(view); GtkTextIter end;
        gtk_text_buffer_get_end_iter(buffer, &end);
        /* GTK's native smooth scroll and the application's pending follow both
         * exist when input arrives, before the next frame is dispatched. */
        gtk_text_view_scroll_to_iter(view, &end, 0, TRUE, 0, 1);
        gboolean handled = FALSE;
        if (input == 0) g_signal_emit_by_name(pointer, "pressed", 1, 950.0, 40.0);
        else if (input == 1) {
            g_signal_emit_by_name(wheel, "scroll", 0.0, -1.0, &handled);
            g_assert_false(handled);
        } else {
            g_signal_emit_by_name(key, "key-pressed", GDK_KEY_Home, 0, GDK_CONTROL_MASK, &handled);
            g_assert_false(handled);
        }
        gtk_adjustment_set_value(a, 0); feed_rows(&f, 8); dispatch(600);
        g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(a), 0, 2);
        if (input == 0) g_signal_emit_by_name(pointer, "released", 1, 950.0, 40.0);
        feed_rows(&f, 8); dispatch(600);
        g_assert_cmpfloat_with_epsilon(gtk_adjustment_get_value(a), 0, 2);
        drive_scroll(&f, TRUE); dispatch(600); assert_bottom(&f);
    }
    /* Input that stays at the bottom must not permanently disable follow. */
    gboolean handled = FALSE;
    g_signal_emit_by_name(wheel, "scroll", 0.0, 1.0, &handled); g_assert_false(handled);
    feed_rows(&f, 8); dispatch(600); assert_bottom(&f);
    g_signal_emit_by_name(pointer, "pressed", 1, 950.0, 40.0);
    g_signal_emit_by_name(pointer, "released", 1, 950.0, 40.0);
    feed_rows(&f, 8); dispatch(600); assert_bottom(&f);
    drive_scroll(&f, TRUE); feed_rows(&f, 8); dispatch(600); assert_bottom(&f);
    dispose_fixture(&f);
}
static void clear_state(gboolean mapped)
{
    Fixture f = fixture(); attach_fixture(&f); if (mapped) map_fixture(&f);
    GtkWidget *row = gtk_widget_get_first_child(f.controls);
    GtkWidget *mode = gtk_widget_get_first_child(row), *button = gtk_widget_get_next_sibling(mode);
    GtkLabel *label = GTK_LABEL(gtk_widget_get_next_sibling(button));
    PangoAttrList *attrs = gtk_label_get_attributes(label);
    g_assert_nonnull(attrs);
    PangoAttrIterator *iterator = pango_attr_list_get_iterator(attrs);
    PangoAttribute *family = pango_attr_iterator_get(iterator, PANGO_ATTR_FAMILY);
    PangoAttribute *features = pango_attr_iterator_get(iterator, PANGO_ATTR_FONT_FEATURES);
    g_assert_nonnull(family); g_assert_nonnull(features);
    g_assert_cmpstr(((PangoAttrString *)family)->value, ==, "monospace");
    g_assert_nonnull(strstr(((PangoAttrFontFeatures *)features)->features, "tnum=1"));
    pango_attr_iterator_destroy(iterator);
    TioSessionConfig config = {.baud="115200", .data_bits="8", .parity="none", .stop_bits="1"};
    for (guint selected = TIO_DISPLAY_TEXT; selected <= TIO_DISPLAY_DUAL; ++selected) {
        for (guint paused = 0; paused < 2; ++paused) {
            tio_crt_display_set_mode(f.display, selected);
            gtk_text_buffer_set_text(gtk_text_view_get_buffer(f.backend.source), "old snapshot\n", -1);
            feed_rows(&f, 80); dispatch(150);
            tio_crt_display_pause(f.display, TRUE);
            GtkTextView *snapshot = tio_crt_display_active_view(f.display);
            g_assert_cmpint(gtk_text_buffer_get_char_count(gtk_text_view_get_buffer(snapshot)), >, 0);
            feed_rows(&f, 2);
            gint64 now = g_get_monotonic_time(); tio_crt_display_tick(f.display, &config, now);
            g_assert_nonnull(strstr(gtk_label_get_text(label), "new lines"));
            if (!paused) tio_crt_display_pause(f.display, FALSE);
            g_autofree gchar *before = g_strdup(gtk_label_get_text(label));
            gchar *end = g_strrstr(before, " B · "); g_assert_nonnull(end); end[2] = '\0';
            tio_crt_display_clear(f.display);
            g_assert_false(tio_crt_display_paused(f.display));
            g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(button)), ==, "Pause");
            g_assert_true(gtk_widget_get_sensitive(mode));
            g_assert_true(g_str_has_prefix(gtk_label_get_text(label), before));
            g_assert_true(g_str_has_suffix(gtk_label_get_text(label), " · 0 lines"));
            g_assert_null(strstr(gtk_label_get_text(label), "new lines"));
            g_assert_cmpint(gtk_text_buffer_get_char_count(gtk_text_view_get_buffer(snapshot)), ==, 0);
            for (guint binary = TIO_DISPLAY_HEX; binary <= TIO_DISPLAY_DUAL; ++binary) {
                tio_crt_display_set_mode(f.display, binary); dispatch(100);
                GtkTextView *view = tio_crt_display_active_view(f.display);
                g_assert_cmpint(gtk_text_buffer_get_char_count(gtk_text_view_get_buffer(view)), ==, 0);
                tio_crt_display_pause(f.display, TRUE); tio_crt_display_pause(f.display, FALSE);
                g_assert_cmpint(gtk_text_buffer_get_char_count(gtk_text_view_get_buffer(view)), ==, 0);
            }
        }
    }
    dispose_fixture(&f);
    /* Verify the sampling window itself survives, not only its formatted text. */
    TioSerialFrames frames; tio_serial_frames_init(&frames, 4096, 1000000);
    tio_serial_frames_feed(&frames, TIO_FRAME_RX, (const guint8 *)"abc\r", 4, 1000000);
    tio_serial_frames_feed(&frames, TIO_FRAME_TX, (const guint8 *)"tx", 2, 1001000);
    tio_serial_frames_sample(&frames, 2000000); tio_serial_frames_pause(&frames, TRUE);
    TioSerialFrames before = frames;
    tio_serial_frames_clear(&frames);
    g_assert_cmpuint(frames.frames.length, ==, 0); g_assert_cmpuint(frames.rows, ==, 0);
    g_assert_cmpuint(frames.text_lines, ==, 0); g_assert_cmpuint(frames.buffered_lines, ==, 0);
    g_assert_false(frames.paused);
    g_assert_cmpint(frames.sampled_us, ==, before.sampled_us);
    for (guint i = 0; i < 2; ++i) {
        g_assert_cmpuint(frames.total[i], ==, before.total[i]);
        g_assert_cmpuint(frames.sampled[i], ==, before.sampled[i]);
        g_assert_cmpfloat(frames.rate[i], ==, before.rate[i]);
    }
    tio_serial_frames_feed(&frames, TIO_FRAME_RX, (const guint8 *)"new\n", 4, 2100000);
    g_assert_cmpuint(frames.rows, ==, 1); g_assert_cmpuint(frames.text_lines, ==, 1);
    g_assert_cmpuint(frames.total[TIO_FRAME_RX], ==, 8);
    tio_serial_frames_clear(&frames);
}
static void clear_display_state(void) { clear_state(FALSE); }
static void mapped_clear_display_state(void) { clear_state(TRUE); }
static void page_owned_lifetime(void)
{
    Fixture f = fixture(); attach_fixture(&f); feed_rows(&f, 80);
    tio_crt_display_set_mode(f.display, TIO_DISPLAY_DUAL);
    GtkTextView *view = g_object_ref(tio_crt_display_active_view(f.display));
    tio_crt_display_set_mode(f.display, TIO_DISPLAY_TEXT);
    tio_crt_display_set_mode(f.display, TIO_DISPLAY_DUAL);
    /* Omitting detach must still cancel pending frame work. A caller holding
     * the view may continue using it without callbacks into the freed page. */
    gpointer page = f.page; g_object_add_weak_pointer(G_OBJECT(f.page), &page);
    g_object_unref(f.page); g_assert_null(page); drain();
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view); GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    gtk_text_buffer_select_range(buffer, &start, &end); drain();
    g_object_unref(view); drain();
}
static void changed(GtkTextBuffer *buffer, gpointer data) { (void)buffer; ++*(guint *)data; }
static void deleted(GtkTextBuffer *buffer, GtkTextIter *start, GtkTextIter *end, gpointer data)
{ (void)buffer; (void)start; (void)end; ++*(guint *)data; }
static void notified(GObject *object, GParamSpec *spec, gpointer data)
{ (void)object; (void)spec; ++*(guint *)data; }
static void incremental_modes_and_idle(void)
{
    Fixture f = fixture(); attach_fixture(&f); TioCrtDisplay *d = f.display;
    g_assert_cmpuint(tio_crt_display_mode(d), ==, TIO_DISPLAY_TEXT);
    g_assert_null(tio_crt_display_active_view(d));
    const guint8 raw[] = {0, 'A', '\n'};
    tio_crt_display_feed(d, TIO_FRAME_RX, raw, sizeof raw, 1000); drain();
    /* Text intake doesn't format or render the independent binary view. */
    GtkWidget *scroll = page_scroll(&f, "display-dual");
    GtkTextView *view = GTK_TEXT_VIEW(gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scroll)));
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    g_assert_cmpint(gtk_text_buffer_get_char_count(buffer), ==, 0);
    tio_crt_display_set_mode(d, TIO_DISPLAY_HEX);
    g_autofree gchar *hex = contents(view);
    g_assert_nonnull(strstr(hex, "RX  00 41 0A")); g_assert_null(strchr(hex, '|'));
    guint deletes = 0, changes = 0;
    g_signal_connect(buffer, "delete-range", G_CALLBACK(deleted), &deletes);
    g_signal_connect(buffer, "changed", G_CALLBACK(changed), &changes);
    GtkTextIter a, b; gtk_text_buffer_get_iter_at_offset(buffer, &a, 4);
    gtk_text_buffer_get_iter_at_offset(buffer, &b, 6); gtk_text_buffer_select_range(buffer, &a, &b);
    tio_crt_display_feed(d, TIO_FRAME_TX, raw, sizeof raw, 26000); drain();
    g_assert_cmpuint(deletes, ==, 0); g_assert_cmpuint(changes, >, 0);
    g_assert_true(gtk_text_buffer_get_selection_bounds(buffer, &a, &b));
    g_autofree gchar *selection = gtk_text_buffer_get_text(buffer, &a, &b, FALSE);
    g_assert_cmpstr(selection, ==, "00");
    g_autofree gchar *appended = contents(view); g_assert_true(g_str_has_prefix(appended, hex));
    gtk_text_buffer_get_start_iter(buffer, &a);
    g_assert_true(gtk_text_iter_has_tag(&a, gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buffer), "display-rx")));
    gtk_text_buffer_get_iter_at_line(buffer, &a, 1);
    g_assert_true(gtk_text_iter_has_tag(&a, gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buffer), "display-tx")));
    tio_crt_display_set_mode(d, TIO_DISPLAY_DUAL);
    g_autofree gchar *dual = contents(view); g_assert_nonnull(strchr(dual, '|'));
    TioSessionConfig config = {.baud="115200", .data_bits="8", .parity="none", .stop_bits="1", .timestamps=TRUE};
    gint64 now = g_get_monotonic_time(); tio_crt_display_tick(d, &config, now); drain();
    g_autofree gchar *stamped = contents(view); g_assert_nonnull(strstr(stamped, "[+0 ms]"));
    g_assert_nonnull(strstr(stamped, "[+25 ms]"));
    config.timestamps = FALSE; tio_crt_display_tick(d, &config, now+250000); drain();
    g_autofree gchar *unstamped = contents(view); g_assert_null(strchr(unstamped, '['));
    GtkWidget *row = gtk_widget_get_first_child(f.controls);
    GtkWidget *mode = gtk_widget_get_first_child(row), *button = gtk_widget_get_next_sibling(mode);
    GtkWidget *label = gtk_widget_get_next_sibling(button);
    g_assert_true(GTK_IS_LABEL(label));
    g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(label)), "115200 8N1"));
    g_assert_null(strchr(gtk_label_get_text(GTK_LABEL(label)), '%'));
    guint writes = 0; changes = 0;
    g_signal_connect(label, "notify::label", G_CALLBACK(notified), &writes);
    g_signal_connect(button, "notify::label", G_CALLBACK(notified), &writes);
    /* Let the transfer rate settle, then verify idle ticks do no GTK writes. */
    for (guint i = 1; i < 80; ++i) tio_crt_display_tick(d, &config, now + i * 250000);
    writes = changes = 0;
    for (guint i = 80; i < 90; ++i) tio_crt_display_tick(d, &config, now + i * 250000);
    drain(); g_assert_cmpuint(writes, ==, 0); g_assert_cmpuint(changes, ==, 0);
    tio_crt_display_detach(f.page); g_object_unref(f.page); drain();
}
static void binary_freeze_resume_prune(void)
{
    Fixture f = fixture(); attach_fixture(&f); TioCrtDisplay *d = f.display;
    tio_crt_display_set_mode(d, TIO_DISPLAY_DUAL);
    tio_crt_display_feed(d, TIO_FRAME_RX, (const guint8 *)"old", 3, 0); drain();
    GtkTextView *view = tio_crt_display_active_view(d);
    tio_crt_display_pause(d, TRUE);
    GtkTextView *frozen = tio_crt_display_active_view(d);
    GtkTextBuffer *frozen_buffer = gtk_text_view_get_buffer(frozen); GtkTextIter frozen_start;
    gtk_text_buffer_get_start_iter(frozen_buffer, &frozen_start);
    g_assert_true(gtk_text_iter_has_tag(&frozen_start,
        gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(frozen_buffer), "display-rx")));
    g_autofree gchar *snapshot = contents(frozen); guint rendered = 0;
    g_signal_connect(gtk_text_view_get_buffer(view), "changed", G_CALLBACK(changed), &rendered);
    guint8 raw[32768]; memset(raw, 'Z', sizeof raw);
    for (guint i = 0; i < 20; ++i) tio_crt_display_feed(d, TIO_FRAME_TX, raw, sizeof raw, 1000+i);
    drain(); g_assert_cmpuint(rendered, ==, 0);
    g_autofree gchar *still = contents(frozen); g_assert_cmpstr(snapshot, ==, still);
    tio_crt_display_pause(d, FALSE); drain();
    g_assert_true(f.backend.bottom); g_assert_true(tio_crt_display_active_view(d) == view);
    g_autofree gchar *resumed = contents(view);
    g_assert_null(strstr(resumed, "6F 6C 64")); g_assert_nonnull(strstr(resumed, "5A 5A"));
    g_assert_cmpuint(strlen(resumed), <=, 256*1024);
    /* Resume catches up once; subsequent idle dispatch cannot rebuild it. */
    rendered = 0; drain(); g_assert_cmpuint(rendered, ==, 0);
    tio_crt_display_set_mode(d, TIO_DISPLAY_TEXT); g_assert_null(tio_crt_display_active_view(d));
    tio_crt_display_detach(f.page); g_object_unref(f.page); drain();
}
/* Capture the whole real ancestor, including rails and production text view.
 * Fatal GTK warnings make a stale thumb allocation fail instead of hiding it. */
static void snapshot_window(Fixture *f)
{
    GdkPaintable *paintable = gtk_widget_paintable_new(f->window);
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot),
        gtk_widget_get_width(f->window), gtk_widget_get_height(f->window));
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    g_assert_nonnull(node); gsk_render_node_unref(node); g_object_unref(paintable);
}
static GtkWidget *assert_external_rails(GtkWidget *scroll)
{
    GtkWidget *page = gtk_widget_get_parent(scroll);
    g_assert_true(GTK_IS_GRID(page));
    GtkWidget *h = gtk_grid_get_child_at(GTK_GRID(page), 0, 1);
    GtkWidget *v = gtk_grid_get_child_at(GTK_GRID(page), 1, 0);
    g_assert_true(GTK_IS_SCROLLBAR(h)); g_assert_true(GTK_IS_SCROLLBAR(v));
    g_assert_true(gtk_widget_get_first_child(page) == h);
    g_assert_true(gtk_widget_get_next_sibling(h) == v);
    g_assert_true(gtk_widget_get_next_sibling(v) == scroll);
    GtkPolicyType hp, vp;
    gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(scroll), &hp, &vp);
    g_assert_cmpint(hp, ==, GTK_POLICY_EXTERNAL); g_assert_cmpint(vp, ==, GTK_POLICY_EXTERNAL);
    GtkAdjustment *ha = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll));
    GtkAdjustment *va = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
    g_assert_true(gtk_scrollbar_get_adjustment(GTK_SCROLLBAR(h)) == ha);
    g_assert_true(gtk_scrollbar_get_adjustment(GTK_SCROLLBAR(v)) == va);
    g_assert_true(gtk_widget_get_mapped(h)); g_assert_true(gtk_widget_get_mapped(v));
    g_assert_cmpint(gtk_widget_get_height(h), >, 0); g_assert_cmpint(gtk_widget_get_width(v), >, 0);
    g_assert_cmpfloat(gtk_adjustment_get_upper(ha), >, gtk_adjustment_get_page_size(ha));
    g_assert_cmpfloat(gtk_adjustment_get_upper(va), >, gtk_adjustment_get_page_size(va));
    return page;
}
static void wheel_on_rail(GtkWidget *rail, double dx, double dy)
{
    GListModel *controllers = gtk_widget_observe_controllers(rail);
    gboolean emitted = FALSE;
    for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        GtkEventController *controller = g_list_model_get_item(controllers, i);
        if (GTK_IS_EVENT_CONTROLLER_SCROLL(controller) &&
            g_signal_handler_find(controller, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, rail)) {
            gboolean handled = FALSE;
            g_signal_emit_by_name(controller, "scroll", dx, dy, &handled);
            g_assert_true(handled); emitted = TRUE;
        }
        g_object_unref(controller);
    }
    g_object_unref(controllers); g_assert_true(emitted);
}
static void mapped_binary_and_frozen_rails(void)
{
    Fixture f = fixture(); attach_fixture(&f);
    gtk_stack_set_hhomogeneous(f.backend.stack, FALSE);
    gtk_stack_set_vhomogeneous(f.backend.stack, FALSE); map_fixture(&f);
    /* Real binary lines are unwrapped; timestamps and a narrow window force
     * horizontal overflow as well as a lazily validated vertical buffer. */
    TioSessionConfig config = {.baud="115200", .data_bits="8", .parity="none", .stop_bits="1", .timestamps=TRUE};
    tio_crt_display_tick(f.display, &config, g_get_monotonic_time());
    gtk_window_set_default_size(GTK_WINDOW(f.window), 420, 300);
    feed_rows(&f, 1000);
    for (guint mode = TIO_DISPLAY_HEX; mode <= TIO_DISPLAY_DUAL; ++mode) {
        tio_crt_display_set_mode(f.display, mode); dispatch(600);
        for (guint frozen = 0; frozen < 2; ++frozen) {
            if (frozen) { tio_crt_display_pause(f.display, TRUE); dispatch(300); }
            GtkTextView *view = tio_crt_display_active_view(f.display);
            GtkWidget *scroll = gtk_widget_get_ancestor(GTK_WIDGET(view), GTK_TYPE_SCROLLED_WINDOW);
            g_assert_true(scroll == page_scroll(&f, frozen ? "display-frozen" : "display-dual"));
            GtkWidget *page = assert_external_rails(scroll);
            GtkWidget *h = gtk_grid_get_child_at(GTK_GRID(page), 0, 1);
            GtkWidget *v = gtk_grid_get_child_at(GTK_GRID(page), 1, 0);
            GtkAdjustment *ha = gtk_scrollbar_get_adjustment(GTK_SCROLLBAR(h));
            GtkAdjustment *va = gtk_scrollbar_get_adjustment(GTK_SCROLLBAR(v));
            gtk_adjustment_set_value(ha, 0); wheel_on_rail(h, 1, 0);
            g_assert_cmpfloat(gtk_adjustment_get_value(ha), >, 0);
            gtk_adjustment_set_value(va, 0); wheel_on_rail(v, 0, 1);
            g_assert_cmpfloat(gtk_adjustment_get_value(va), >, 0);
            for (guint frame = 0; frame < 4; ++frame) {
                gtk_adjustment_set_value(ha, frame % 2 ? 0 : gtk_adjustment_get_upper(ha));
                gtk_adjustment_set_value(va, frame % 2 ? 0 : gtk_adjustment_get_upper(va));
                if (!frozen) feed_rows(&f, 8);
                gtk_window_set_default_size(GTK_WINDOW(f.window), 420 + frame * 12, 300 + frame * 8);
                dispatch(100); snapshot_window(&f);
            }
            if (frozen) { tio_crt_display_pause(f.display, FALSE); dispatch(300); }
        }
    }
    /* Frozen plain text uses the same production scroller. The resting live
     * backend stays the original stack child, with no added rail row. */
    tio_crt_display_set_mode(f.display, TIO_DISPLAY_TEXT);
    g_assert_true(gtk_stack_get_visible_child(f.backend.stack) == GTK_WIDGET(f.backend.source));
    g_assert_true(gtk_widget_get_parent(GTK_WIDGET(f.backend.source)) == GTK_WIDGET(f.backend.stack));
    g_autoptr(GString) text = g_string_new(NULL);
    for (guint row = 0; row < 100; ++row) {
        for (guint col = 0; col < 200; ++col) g_string_append_c(text, 'A');
        g_string_append_c(text, '\n');
    }
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(f.backend.source), text->str, -1);
    tio_crt_display_pause(f.display, TRUE); dispatch(300);
    assert_external_rails(page_scroll(&f, "display-frozen")); snapshot_window(&f);
    dispose_fixture(&f);
}
static void retained_scrolls_after_detach(void)
{
    Fixture f = fixture(); attach_fixture(&f); feed_rows(&f, 80);
    tio_crt_display_set_mode(f.display, TIO_DISPLAY_DUAL);
    GtkWidget *scroll = g_object_ref(page_scroll(&f, "display-dual"));
    GtkTextView *view = g_object_ref(tio_crt_display_active_view(f.display));
    g_autoptr(GtkEventController) pointer = capture_controller(scroll, GTK_TYPE_GESTURE_CLICK, f.display);
    g_autoptr(GtkEventController) wheel = capture_controller(scroll, GTK_TYPE_EVENT_CONTROLLER_SCROLL, f.display);
    g_autoptr(GtkEventController) key = capture_controller(scroll, GTK_TYPE_EVENT_CONTROLLER_KEY, f.display);
    GtkAdjustment *old = g_object_ref(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll)));
    gtk_scrolled_window_set_vadjustment(GTK_SCROLLED_WINDOW(scroll), NULL);
    gtk_scrolled_window_set_hadjustment(GTK_SCROLLED_WINDOW(scroll), NULL);
    GtkAdjustment *current = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
    g_assert_true(old != current);
    g_assert_cmpuint(g_signal_handler_find(old, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, f.display), ==, 0);
    g_assert_cmpuint(g_signal_handler_find(current, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, f.display), !=, 0);
    GtkWidget *rails = gtk_widget_get_parent(scroll);
    g_assert_true(gtk_scrollbar_get_adjustment(GTK_SCROLLBAR(gtk_grid_get_child_at(GTK_GRID(rails), 1, 0))) == current);
    g_assert_true(gtk_scrollbar_get_adjustment(GTK_SCROLLBAR(gtk_grid_get_child_at(GTK_GRID(rails), 0, 1))) ==
        gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll)));
    tio_crt_display_pause(f.display, TRUE);
    GtkWidget *frozen = g_object_ref(page_scroll(&f, "display-frozen"));
    GtkTextView *snapshot = g_object_ref(tio_crt_display_active_view(f.display));
    dispose_fixture(&f);
    gtk_adjustment_configure(old, 40, 0, 3000, 10, 100, 200); g_object_unref(old);
    /* Rails/wrapper may already be gone. Retained scrolls, views and even
     * controller references must never call the freed display/backend. */
    gboolean handled = FALSE;
    g_signal_emit_by_name(pointer, "pressed", 1, 0.0, 0.0);
    g_signal_emit_by_name(wheel, "scroll", 0.0, -1.0, &handled);
    g_signal_emit_by_name(key, "key-pressed", GDK_KEY_Home, 0, 0, &handled);
    GtkWidget *scrolls[] = {scroll, frozen};
    for (guint i = 0; i < G_N_ELEMENTS(scrolls); ++i) {
        GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scrolls[i]));
        gtk_adjustment_configure(a, 20, 0, 2000, 10, 100, 200);
        gtk_scrolled_window_set_hadjustment(GTK_SCROLLED_WINDOW(scrolls[i]), NULL);
        gtk_scrolled_window_set_vadjustment(GTK_SCROLLED_WINDOW(scrolls[i]), NULL);
        g_object_unref(scrolls[i]);
    }
    GtkTextIter a, b; GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    gtk_text_buffer_get_bounds(buffer, &a, &b); gtk_text_buffer_select_range(buffer, &a, &b);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(snapshot), "retained snapshot", -1);
    drain(); g_object_unref(view); g_object_unref(snapshot); drain();
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    if (!gtk_init_check()) return 77;
    g_test_add_func("/w6/display/frozen-selectable-snapshot", freeze_snapshot);
    g_test_add_func("/w6/display/incremental-modes-idle", incremental_modes_and_idle);
    g_test_add_func("/w6/display/binary-freeze-prune-resume", binary_freeze_resume_prune);
    g_test_add_func("/w6/display/mapped-follow-reading-resume", mapped_follow_reading_and_resume);
    g_test_add_func("/w6/display/mapped-native-inputs-pending-follow", mapped_native_inputs_pending_follow);
    g_test_add_func("/w6/display/clear-state-preserve-session", clear_display_state);
    g_test_add_func("/w6/display/mapped-clear-state-preserve-session", mapped_clear_display_state);
    g_test_add_func("/w6/display/page-owned-lifetime", page_owned_lifetime);
    g_test_add_func("/w6/display/mapped-binary-frozen-external-rails", mapped_binary_and_frozen_rails);
    g_test_add_func("/w6/display/retained-scrolls-after-detach", retained_scrolls_after_detach);
    return g_test_run();
}
