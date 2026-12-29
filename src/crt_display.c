/* SPDX-License-Identifier: GPL-3.0-only */
#include "crt_display.h"
#include "crt_scroll.h"
#include "ui_adaptive_bar.h"
#include "ui_adaptive_controls.h"
#include "workspace_ui.h"
#include <string.h>
#define DISPLAY_LIMIT (256 * 1024)
#define SNAPSHOT_CHARS (64 * 1024)
struct _TioCrtDisplay {
    TioSerialFrames frames;
    GtkStack *stack;
    GtkTextView *dual, *snapshot;
    GtkAdjustment *follow_adjustment;
    GtkWidget *dual_scroll, *snapshot_scroll, *dual_page, *snapshot_page, *controls;
    GtkDropDown *mode;
    GtkButton *pause;
    GtkLabel *status, *telemetry;
    GtkTextTag *rx, *tx;
    GtkEventController *pointer, *scroll, *key;
    TioDisplayTranslate tr;
    TioDisplaySnapshot take_snapshot;
    TioDisplayLive live;
    gpointer backend;
    guint selected, redraw;
    guint follow_tick, settled;
    gboolean dirty, rebuild, timestamps, pointer_down;
    gboolean follow_pending, follow_enabled, adjusting, geometry_changed;
    gboolean toolbar_set;
    double follow_upper, follow_page, geometry_value;
    guint64 rendered_first, rendered_last, frozen_text_lines;
    gint64 status_us;
    gchar *status_prefix, *framing;
};
static void snapshot_bounds(GtkTextView *view, GtkTextIter *start, GtkTextIter *end, gint *top_line);
static void update_status(TioCrtDisplay *d);
static void cancel_follow(TioCrtDisplay *d)
{
    gboolean enabled = d->follow_enabled;
    d->follow_pending = d->follow_enabled = FALSE;
    if (d->follow_tick) gtk_widget_remove_tick_callback(GTK_WIDGET(d->dual), d->follow_tick);
    d->follow_tick = 0;
    if (enabled) {
        GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(d->dual_scroll));
        /* Stop an in-flight GTK adjustment animation before native input runs. */
        gtk_adjustment_set_value(a, gtk_adjustment_get_value(a));
    }
}
/* GtkTextView validates tall buffers lazily. Retry after allocation and later
 * geometry changes, without leaving a queued scroll_to_mark that could run
 * after cancellation. Never move insertion/selection marks. */
static gboolean follow_frame(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    (void)clock; TioCrtDisplay *d = data;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(d->dual);
    if (!d->follow_pending || d->frames.paused || d->pointer_down || d->selected == TIO_DISPLAY_TEXT) {
        d->follow_pending = FALSE; d->follow_tick = 0; return G_SOURCE_REMOVE;
    }
    if (!gtk_widget_get_mapped(widget)) return G_SOURCE_CONTINUE;
    GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(d->dual_scroll));
    d->geometry_changed = FALSE; d->adjusting = TRUE;
    GtkTextIter end;
    gtk_text_buffer_get_iter_at_mark(buffer, &end, gtk_text_buffer_get_mark(buffer, "display-bottom"));
    /* Immediate scrolling validates the destination using GTK's current layout
     * estimate. set_value also cancels its smooth animation; later validation
     * can retry only while follow_enabled still belongs to the application. */
    gtk_text_view_scroll_to_iter(d->dual, &end, 0, TRUE, 0, 1);
    double upper = gtk_adjustment_get_upper(a), page = gtk_adjustment_get_page_size(a);
    gtk_adjustment_set_value(a, MAX(gtk_adjustment_get_lower(a), upper - page));
    d->adjusting = FALSE;
    d->settled = upper == d->follow_upper && page == d->follow_page && page > 0 ? d->settled + 1 : 0;
    d->follow_upper = upper; d->follow_page = page;
    if (d->settled < 3) return G_SOURCE_CONTINUE;
    d->follow_pending = FALSE; d->follow_tick = 0; return G_SOURCE_REMOVE;
}
static void bottom(TioCrtDisplay *d)
{
    GtkTextView *view = d->dual;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view); GtkTextIter end;
    if (d->pointer_down) return;
    gtk_text_buffer_get_end_iter(buffer, &end);
    GtkTextMark *mark = gtk_text_buffer_get_mark(buffer, "display-bottom");
    if (!mark) mark = gtk_text_buffer_create_mark(buffer, "display-bottom", &end, FALSE);
    else gtk_text_buffer_move_mark(buffer, mark, &end);
    d->follow_pending = d->follow_enabled = TRUE; d->settled = 0;
    if (!d->follow_tick) d->follow_tick = gtk_widget_add_tick_callback(GTK_WIDGET(view), follow_frame, d, NULL);
}
static gboolean at_bottom(TioCrtDisplay *d)
{
    GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(d->dual_scroll));
    return gtk_adjustment_get_page_size(a) > 0 && gtk_adjustment_get_value(a) >=
        gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a) - 2;
}
static void resume_at_bottom(TioCrtDisplay *d)
{
    if (!d->frames.paused && d->selected != TIO_DISPLAY_TEXT && !d->pointer_down &&
        !gtk_text_buffer_get_has_selection(gtk_text_view_get_buffer(d->dual)) && at_bottom(d))
        d->follow_enabled = TRUE;
}
static gboolean following(TioCrtDisplay *d)
{
    return d->follow_enabled && !d->pointer_down &&
        !gtk_text_buffer_get_has_selection(gtk_text_view_get_buffer(d->dual)) &&
        (d->follow_pending || at_bottom(d));
}
static void render(TioCrtDisplay *d)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(d->dual);
    if (d->rebuild) {
        gtk_text_buffer_set_text(buffer, "", 0);
        d->rendered_first = d->rendered_last = 0; d->rebuild = FALSE;
    }
    TioSerialFrame *head = g_queue_peek_head(&d->frames.frames);
    if (head && d->rendered_first && head->sequence > d->rendered_first) {
        guint64 removed = MIN(head->sequence - d->rendered_first, d->rendered_last - d->rendered_first + 1);
        GtkTextIter start, end;
        gtk_text_buffer_get_start_iter(buffer, &start);
        gtk_text_buffer_get_iter_at_line(buffer, &end, (gint)removed);
        gtk_text_buffer_delete(buffer, &start, &end);
        d->rendered_first += removed;
    }
    /* Walk only rows added since the previous render, never the whole retained
     * buffer on a timer tick. The first render/mode change traverses it once. */
    GList *first = d->frames.frames.tail;
    while (first && ((TioSerialFrame *)first->data)->sequence > d->rendered_last) first = first->prev;
    first = first ? first->next : d->frames.frames.head;
    gtk_text_buffer_begin_irreversible_action(buffer);
    for (GList *item = first; item; item = item->next) {
        TioSerialFrame *row = item->data; GtkTextIter end;
        g_autofree gchar *text = tio_serial_frame_format(row, d->selected, d->timestamps);
        gtk_text_buffer_get_end_iter(buffer, &end);
        gtk_text_buffer_insert_with_tags(buffer, &end, text, -1,
            row->direction == TIO_FRAME_RX ? d->rx : d->tx, NULL);
        if (!d->rendered_first || d->rendered_first > d->rendered_last) d->rendered_first = row->sequence;
        d->rendered_last = row->sequence;
    }
    gtk_text_buffer_end_irreversible_action(buffer); d->dirty = FALSE;
}
static gboolean redraw(gpointer data)
{
    TioCrtDisplay *d = data; d->redraw = 0;
    if (!d->frames.paused && d->selected != TIO_DISPLAY_TEXT && d->dirty) {
        gboolean follow = following(d); render(d); if (follow) bottom(d);
    }
    return G_SOURCE_REMOVE;
}
static void queue_redraw(TioCrtDisplay *d)
{
    if (!d->frames.paused && d->selected != TIO_DISPLAY_TEXT && d->dirty && !d->redraw)
        d->redraw = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, redraw, d, NULL);
}
static void show_live(TioCrtDisplay *d, gboolean follow)
{
    if (d->selected == TIO_DISPLAY_TEXT) cancel_follow(d);
    d->live(d->backend, d->selected, follow);
    if (d->selected != TIO_DISPLAY_TEXT) {
        if (d->dirty) render(d);
        gtk_stack_set_visible_child(d->stack, d->dual_page);
        if (follow) bottom(d);
    }
}
void tio_crt_display_pause(TioCrtDisplay *d, gboolean pause)
{
    if (!d || pause == d->frames.paused) return;
    if (pause) {
        cancel_follow(d);
        if (d->selected != TIO_DISPLAY_TEXT && d->dirty) render(d);
        gint line = 0;
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(d->snapshot);
        if (d->selected != TIO_DISPLAY_TEXT) {
            GtkTextIter start, end, insert;
            snapshot_bounds(d->dual, &start, &end, &line);
            gtk_text_buffer_set_text(buffer, "", 0);
            gtk_text_buffer_get_start_iter(buffer, &insert);
            /* Shared tag table preserves RX/TX colors in the frozen snapshot. */
            gtk_text_buffer_insert_range(buffer, &insert, &start, &end);
        } else {
            g_autofree gchar *text = d->take_snapshot(d->backend, &line);
            gtk_text_buffer_set_text(buffer, text ? text : "", -1);
        }
        gtk_stack_set_visible_child(d->stack, d->snapshot_page);
        GtkTextIter iter;
        gtk_text_buffer_get_iter_at_line(buffer, &iter, line);
        GtkTextMark *mark = gtk_text_buffer_get_mark(buffer, "display-viewport");
        if (!mark) mark = gtk_text_buffer_create_mark(buffer, "display-viewport", &iter, FALSE);
        else gtk_text_buffer_move_mark(buffer, mark, &iter);
        gtk_text_view_scroll_to_mark(d->snapshot, mark, 0, TRUE, 0, 0);
        d->frozen_text_lines = d->frames.text_lines;
    }
    tio_serial_frames_pause(&d->frames, pause); d->status_us = 0;
    gtk_button_set_label(d->pause, d->tr(pause ? "Resume" : "Pause"));
    gtk_widget_set_sensitive(GTK_WIDGET(d->mode), !pause);
    if (!pause) {
        show_live(d, TRUE);
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(d->snapshot), "", 0);
    }
}
gboolean tio_crt_display_paused(TioCrtDisplay *d) { return d && d->frames.paused; }
void tio_crt_display_clear(TioCrtDisplay *d)
{
    if (!d) return;
    cancel_follow(d); g_clear_handle_id(&d->redraw, g_source_remove);
    tio_serial_frames_clear(&d->frames);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(d->dual), "", 0);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(d->snapshot), "", 0);
    d->rendered_first = d->rendered_last = d->frozen_text_lines = 0;
    d->dirty = d->rebuild = FALSE; d->pointer_down = FALSE;
    gtk_button_set_label(d->pause, d->tr("Pause"));
    gtk_widget_set_sensitive(GTK_WIDGET(d->mode), TRUE);
    show_live(d, TRUE); update_status(d);
}
guint tio_crt_display_mode(TioCrtDisplay *d) { return d ? d->selected : TIO_DISPLAY_TEXT; }
GtkTextView *tio_crt_display_active_view(TioCrtDisplay *d)
{
    if (!d) return NULL;
    return d->frames.paused ? d->snapshot : d->selected != TIO_DISPLAY_TEXT ? d->dual : NULL;
}
void tio_crt_display_reselect(TioCrtDisplay *d)
{
    if (!d) return;
    if (d->frames.paused) gtk_stack_set_visible_child(d->stack, d->snapshot_page);
    else if (d->selected != TIO_DISPLAY_TEXT) gtk_stack_set_visible_child(d->stack, d->dual_page);
}
static void pause_clicked(GtkButton *button, gpointer data)
{
    (void)button; TioCrtDisplay *d = data; tio_crt_display_pause(d, !d->frames.paused);
}
static void mode_changed(GObject *object, GParamSpec *spec, gpointer data)
{
    (void)object; (void)spec; TioCrtDisplay *d = data;
    guint mode = gtk_drop_down_get_selected(d->mode);
    if (mode > TIO_DISPLAY_DUAL || mode == d->selected) return;
    d->selected = mode; d->dirty = d->rebuild = TRUE; d->status_us = 0;
    show_live(d, TRUE);
}
static void pointer_pressed(GtkGestureClick *gesture, gint count, double x, double y, gpointer data)
{ (void)gesture; (void)count; (void)x; (void)y; TioCrtDisplay *d = data; d->pointer_down = TRUE; cancel_follow(d); }
static void pointer_released(GtkGestureClick *gesture, gint count, double x, double y, gpointer data)
{
    (void)gesture; (void)count; (void)x; (void)y; TioCrtDisplay *d = data;
    d->pointer_down = FALSE; resume_at_bottom(d);
}
static void pointer_stopped(GtkGestureClick *gesture, gpointer data)
{ (void)gesture; ((TioCrtDisplay *)data)->pointer_down = FALSE; }
static void pointer_cancel(GtkGesture *gesture, GdkEventSequence *sequence, gpointer data)
{ (void)gesture; (void)sequence; ((TioCrtDisplay *)data)->pointer_down = FALSE; }
static void pointer_unmap(GtkWidget *widget, gpointer data)
{ (void)widget; ((TioCrtDisplay *)data)->pointer_down = FALSE; }
static gboolean manual_scroll(GtkEventControllerScroll *controller, double dx, double dy, gpointer data)
{
    (void)controller;
    if (dx || dy) { cancel_follow(data); if (dy > 0 && !dx) resume_at_bottom(data); }
    return FALSE;
}
static gboolean scroll_child(GtkScrolledWindow *scroll, GtkScrollType type, gboolean horizontal, gpointer data)
{
    (void)scroll;
    if (!horizontal) {
        cancel_follow(data);
        if (type == GTK_SCROLL_END || type == GTK_SCROLL_STEP_FORWARD || type == GTK_SCROLL_PAGE_FORWARD ||
            type == GTK_SCROLL_STEP_DOWN || type == GTK_SCROLL_PAGE_DOWN) resume_at_bottom(data);
    }
    return FALSE;
}
static gboolean manual_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state, gpointer data)
{
    (void)controller; (void)code; (void)state;
    if (key == GDK_KEY_Up || key == GDK_KEY_Down || key == GDK_KEY_Page_Up || key == GDK_KEY_Page_Down ||
        key == GDK_KEY_Home || key == GDK_KEY_End) cancel_follow(data);
    if (key == GDK_KEY_Down || key == GDK_KEY_Page_Down || key == GDK_KEY_End) resume_at_bottom(data);
    return FALSE;
}
static void selection_changed(GObject *object, GParamSpec *spec, gpointer data)
{ (void)spec; if (gtk_text_buffer_get_has_selection(GTK_TEXT_BUFFER(object))) cancel_follow(data); }
static void adjustment_changed(GtkAdjustment *adjustment, gpointer data)
{
    TioCrtDisplay *d = data;
    double value = gtk_adjustment_get_value(adjustment);
    gboolean layout_value = d->geometry_changed && value == d->geometry_value;
    d->geometry_changed = FALSE;
    if (d->adjusting || d->frames.paused || d->selected == TIO_DISPLAY_TEXT || layout_value) return;
    if (value < gtk_adjustment_get_upper(adjustment) - gtk_adjustment_get_page_size(adjustment) - 2) {
        if (d->follow_enabled) cancel_follow(d);
    } else if (gtk_adjustment_get_page_size(adjustment) > 0 &&
        gtk_adjustment_get_upper(adjustment) > gtk_adjustment_get_page_size(adjustment)) {
        /* A reader explicitly returning to the bottom enables future follow. */
        d->follow_enabled = TRUE;
    }
}
static void adjustment_layout_changed(GtkAdjustment *adjustment, gpointer data)
{
    TioCrtDisplay *d = data;
    d->geometry_changed = TRUE;
    /* configure() has already applied its value before emitting changed. Only
     * that exact value belongs to layout, not every scroll until the next tick. */
    d->geometry_value = gtk_adjustment_get_value(adjustment);
    /* A later validation may discover more rows after the initial frame
     * callbacks settled. Only an uninterrupted bottom-follow may retry. */
    if (d->follow_enabled && !d->frames.paused && d->selected != TIO_DISPLAY_TEXT) bottom(d);
}
static void adjustment_rebind(GObject *scroll, GParamSpec *spec, gpointer data)
{
    (void)spec; TioCrtDisplay *d = data;
    if (d->follow_adjustment) g_signal_handlers_disconnect_by_data(d->follow_adjustment, d);
    g_set_object(&d->follow_adjustment, gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll)));
    d->geometry_changed = FALSE;
    g_signal_connect(d->follow_adjustment, "value-changed", G_CALLBACK(adjustment_changed), d);
    g_signal_connect(d->follow_adjustment, "changed", G_CALLBACK(adjustment_layout_changed), d);
    if (d->follow_enabled && !d->frames.paused && d->selected != TIO_DISPLAY_TEXT) bottom(d);
}
static GtkWidget *view_new(GtkTextView **view, GtkWidget **scroll)
{
    *view = GTK_TEXT_VIEW(gtk_text_view_new()); tio_ui_console_text(*view);
    gtk_text_view_set_wrap_mode(*view, GTK_WRAP_NONE);
    *scroll = gtk_scrolled_window_new();
    gtk_widget_add_css_class(*scroll, "tio-terminal-viewport");
    gtk_widget_set_hexpand(*scroll, TRUE); gtk_widget_set_vexpand(*scroll, TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(*scroll), GTK_WIDGET(*view));
    return tio_crt_scroll_page(GTK_SCROLLED_WINDOW(*scroll));
}
static void disconnect_controls(TioCrtDisplay *d)
{
    g_signal_handlers_disconnect_by_data(d->mode, d);
    g_signal_handlers_disconnect_by_data(d->pause, d);
    if (d->toolbar_set) {
        /* The bar can outlive this display and owns its items. Keep only the
         * controls alive, never the bar/page, and make retained items inert. */
        gtk_widget_set_sensitive(GTK_WIDGET(d->pause), FALSE);
        gtk_widget_set_visible(GTK_WIDGET(d->pause), FALSE);
        gtk_widget_set_sensitive(GTK_WIDGET(d->telemetry), FALSE);
        gtk_widget_set_visible(GTK_WIDGET(d->telemetry), FALSE);
    }
}
static void display_free(gpointer data)
{
    TioCrtDisplay *d = data;
    disconnect_controls(d);
    g_clear_handle_id(&d->redraw, g_source_remove);
    cancel_follow(d);
    g_signal_handlers_disconnect_by_data(d->dual, d);
    g_signal_handlers_disconnect_by_data(d->dual_scroll, d);
    g_signal_handlers_disconnect_by_data(gtk_text_view_get_buffer(d->dual), d);
    g_signal_handlers_disconnect_by_data(d->follow_adjustment, d);
    g_signal_handlers_disconnect_by_data(d->pointer, d);
    g_signal_handlers_disconnect_by_data(d->scroll, d);
    g_signal_handlers_disconnect_by_data(d->key, d);
    tio_serial_frames_clear(&d->frames);
    g_clear_object(&d->follow_adjustment);
    g_object_unref(d->dual_page);
    g_object_unref(d->mode); g_object_unref(d->pause); g_clear_object(&d->telemetry);
    g_free(d->status_prefix); g_free(d->framing); g_free(d);
}
TioCrtDisplay *tio_crt_display_attach(GtkWidget *page, GtkStack *stack, GtkBox *controls,
    TioDisplayTranslate tr, TioDisplaySnapshot snapshot, TioDisplayLive live, gpointer backend)
{
    TioCrtDisplay *existing = tio_crt_display_get(page); if (existing) return existing;
    TioCrtDisplay *d = g_new0(TioCrtDisplay, 1);
    d->stack = stack; d->tr = tr; d->take_snapshot = snapshot; d->live = live; d->backend = backend;
    tio_serial_frames_init(&d->frames, DISPLAY_LIMIT, g_get_monotonic_time());
    d->dual_page = view_new(&d->dual, &d->dual_scroll);
    d->snapshot_page = view_new(&d->snapshot, &d->snapshot_scroll);
    /* Page-owned data may finalize after GtkStack has released its children.
     * Keep the live view alive until its pending callbacks are disconnected. */
    g_object_ref_sink(d->dual_page);
    gtk_stack_add_named(stack, d->dual_page, "display-dual");
    gtk_stack_add_named(stack, d->snapshot_page, "display-frozen");
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(d->dual);
    gtk_text_buffer_set_enable_undo(buffer, FALSE);
    GtkTextBuffer *frozen = gtk_text_buffer_new(gtk_text_buffer_get_tag_table(buffer));
    gtk_text_buffer_set_enable_undo(frozen, FALSE);
    gtk_text_view_set_buffer(d->snapshot, frozen); g_object_unref(frozen);
    d->rx = gtk_text_buffer_create_tag(buffer, "display-rx", "foreground", "#8EC9A3", NULL);
    d->tx = gtk_text_buffer_create_tag(buffer, "display-tx", "foreground", "#FFC16E", NULL);
    GtkGesture *pointer = gtk_gesture_click_new();
    d->pointer = GTK_EVENT_CONTROLLER(pointer);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(pointer), GTK_PHASE_CAPTURE);
    g_signal_connect(pointer, "pressed", G_CALLBACK(pointer_pressed), d);
    g_signal_connect(pointer, "released", G_CALLBACK(pointer_released), d);
    g_signal_connect(pointer, "stopped", G_CALLBACK(pointer_stopped), d);
    g_signal_connect(pointer, "cancel", G_CALLBACK(pointer_cancel), d);
    g_signal_connect(d->dual, "unmap", G_CALLBACK(pointer_unmap), d);
    gtk_widget_add_controller(d->dual_page, GTK_EVENT_CONTROLLER(pointer));
    GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
    d->scroll = scroll;
    gtk_event_controller_set_propagation_phase(scroll, GTK_PHASE_CAPTURE);
    g_signal_connect(scroll, "scroll", G_CALLBACK(manual_scroll), d);
    gtk_widget_add_controller(d->dual_page, scroll);
    g_signal_connect(d->dual_scroll, "scroll-child", G_CALLBACK(scroll_child), d);
    GtkEventController *key = gtk_event_controller_key_new();
    d->key = key;
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(manual_key), d);
    gtk_widget_add_controller(d->dual_page, key);
    g_signal_connect(buffer, "notify::has-selection", G_CALLBACK(selection_changed), d);
    g_signal_connect(d->dual_scroll, "notify::vadjustment", G_CALLBACK(adjustment_rebind), d);
    adjustment_rebind(G_OBJECT(d->dual_scroll), NULL, d);
    d->controls = tio_ui_wrap_row(6); gtk_box_append(controls, d->controls);
    const char *modes[] = {tr("Text"), tr("HEX"), tr("HEX + ASCII"), NULL};
    d->mode = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(modes));
    tio_adaptive_dropdown_configure(d->mode, FALSE);
    g_object_ref_sink(d->mode); gtk_box_append(GTK_BOX(d->controls), GTK_WIDGET(d->mode));
    gtk_widget_set_tooltip_text(GTK_WIDGET(d->mode), tr("Display mode"));
    d->pause = GTK_BUTTON(gtk_button_new_with_label(tr("Pause")));
    gtk_widget_set_tooltip_text(GTK_WIDGET(d->pause), tr("Pause display"));
    g_object_ref_sink(d->pause); gtk_box_append(GTK_BOX(d->controls), GTK_WIDGET(d->pause));
    d->status = GTK_LABEL(gtk_label_new("")); gtk_label_set_xalign(d->status, 0);
    PangoAttrList *attrs = pango_attr_list_new();
#ifdef G_OS_WIN32
    pango_attr_list_insert(attrs, pango_attr_family_new("Consolas,Cascadia Mono,Microsoft YaHei UI,monospace"));
#else
    pango_attr_list_insert(attrs, pango_attr_family_new("monospace"));
#endif
    pango_attr_list_insert(attrs, pango_attr_font_features_new("tnum=1"));
    gtk_label_set_attributes(d->status, attrs); pango_attr_list_unref(attrs);
    tio_ui_wrap_label(d->status, 24); gtk_widget_add_css_class(GTK_WIDGET(d->status), "dim-label");
    gtk_box_append(GTK_BOX(d->controls), GTK_WIDGET(d->status));
    g_signal_connect(d->mode, "notify::selected", G_CALLBACK(mode_changed), d);
    g_signal_connect(d->pause, "clicked", G_CALLBACK(pause_clicked), d);
    g_object_set_data_full(G_OBJECT(page), "tio-crt-display", d, display_free); return d;
}
void tio_crt_display_set_toolbar(TioCrtDisplay *d, GtkWidget *toolbar, GtkWidget *clear, GtkWidget *lines)
{
    if (!d || !toolbar || d->toolbar_set) return;
    d->telemetry = GTK_LABEL(gtk_label_new(""));
    g_object_ref_sink(d->telemetry);
    gtk_label_set_single_line_mode(d->telemetry, TRUE);
    gtk_label_set_xalign(d->telemetry, 0);
    /* Fixed count fields need equal glyph advances, including spaces/units. */
    PangoAttrList *attrs = pango_attr_list_new();
#ifdef G_OS_WIN32
    pango_attr_list_insert(attrs, pango_attr_family_new("Consolas,Cascadia Mono,Microsoft YaHei UI,monospace"));
#else
    pango_attr_list_insert(attrs, pango_attr_family_new("monospace"));
#endif
    pango_attr_list_insert(attrs, pango_attr_font_features_new("tnum=1"));
    gtk_label_set_attributes(d->telemetry, attrs); pango_attr_list_unref(attrs);
    gtk_widget_add_css_class(GTK_WIDGET(d->telemetry), "tio-telemetry");
    gtk_box_remove(GTK_BOX(d->controls), GTK_WIDGET(d->pause));
    tio_adaptive_bar_append(toolbar, GTK_WIDGET(d->pause), 70);
    tio_adaptive_bar_append(toolbar, clear, 60);
    tio_adaptive_bar_append(toolbar, GTK_WIDGET(d->telemetry), 40);
    tio_adaptive_bar_append(toolbar, lines, 10);
    d->toolbar_set = TRUE;
    update_status(d);
}
void tio_crt_display_set_mode(TioCrtDisplay *d, guint mode)
{
    if (d && !d->frames.paused && mode <= TIO_DISPLAY_DUAL) gtk_drop_down_set_selected(d->mode, mode);
}
TioCrtDisplay *tio_crt_display_get(GtkWidget *page)
{
    return page ? g_object_get_data(G_OBJECT(page), "tio-crt-display") : NULL;
}
void tio_crt_display_detach(GtkWidget *page)
{
    TioCrtDisplay *d = tio_crt_display_get(page); if (!d) return;
    disconnect_controls(d);
    cancel_follow(d);
    g_signal_handlers_disconnect_by_data(gtk_text_view_get_buffer(d->dual), d);
    g_signal_handlers_disconnect_by_data(d->follow_adjustment, d);
    gtk_stack_remove(d->stack, d->dual_page); gtk_stack_remove(d->stack, d->snapshot_page);
    gtk_box_remove(GTK_BOX(gtk_widget_get_parent(d->controls)), d->controls);
    g_object_set_data(G_OBJECT(page), "tio-crt-display", NULL);
}
void tio_crt_display_feed(TioCrtDisplay *d, TioFrameDirection dir, const guint8 *bytes, gsize length, gint64 arrival)
{
    if (!d || !length) return;
    /* Old attachment callers passed epoch microseconds. Keep them usable until
     * migrated, but never use a wall clock value to calculate a frame gap. */
    gint64 now = g_get_monotonic_time();
    if (arrival > now && arrival - now > G_TIME_SPAN_DAY) arrival = now;
    tio_serial_frames_feed(&d->frames, dir, bytes, length, arrival); d->dirty = TRUE;
    queue_redraw(d);
}
static void rate_text(double rate, gchar *out, gsize size)
{
    if (rate >= 1000) g_snprintf(out, size, "%.1f KB/s", rate / 1000);
    else g_snprintf(out, size, "%.0f B/s", rate);
}
static void count_text(guint64 count, gchar *out, gsize size)
{
    /* Exactly four ASCII cells through UINT64_MAX; precision lives in tooltip. */
    if (count < 1000) { g_snprintf(out, size, "%4" G_GUINT64_FORMAT, count); return; }
    const char units[] = "KMGTPE";
    guint64 divisor = 1000;
    guint unit = 0;
    while (unit < G_N_ELEMENTS(units) - 2 &&
        (count / divisor > 999 || (count / divisor == 999 && count % divisor >= divisor / 2))) {
        divisor *= 1000; ++unit;
    }
    /* Divide before rounding so neither scaling nor rounding can overflow. */
    guint64 whole = count / divisor, remainder = count % divisor, step = divisor / 10;
    guint64 tenths = whole * 10 + remainder / step + (remainder % step >= step / 2);
    if (tenths < 100)
        g_snprintf(out, size, "%u.%u%c", (guint)(tenths / 10), (guint)(tenths % 10), units[unit]);
    else
        g_snprintf(out, size, "%3" G_GUINT64_FORMAT "%c", whole + (remainder >= divisor / 2), units[unit]);
}
static void translations(TioCrtDisplay *d)
{
    const char *label = d->tr(d->frames.paused ? "Resume" : "Pause");
    if (g_strcmp0(gtk_button_get_label(d->pause), label)) gtk_button_set_label(d->pause, label);
    const char *tip = d->tr(d->frames.paused ? "Resume display" : "Pause display");
    if (g_strcmp0(gtk_widget_get_tooltip_text(GTK_WIDGET(d->pause)), tip))
        gtk_widget_set_tooltip_text(GTK_WIDGET(d->pause), tip);
    const char *ids[] = {"Text", "HEX", "HEX + ASCII"};
    GtkStringList *model = GTK_STRING_LIST(gtk_drop_down_get_model(d->mode));
    for (guint i = 0; i < G_N_ELEMENTS(ids); ++i) {
        const char *translated = d->tr(ids[i]);
        if (g_strcmp0(gtk_string_list_get_string(model, i), translated)) {
            g_signal_handlers_block_by_func(d->mode, G_CALLBACK(mode_changed), d);
            const char *items[] = {translated, NULL}; gtk_string_list_splice(model, i, 1, items);
            gtk_drop_down_set_selected(d->mode, d->selected);
            g_signal_handlers_unblock_by_func(d->mode, G_CALLBACK(mode_changed), d);
        }
    }
    label = d->tr("Display mode");
    if (g_strcmp0(gtk_widget_get_tooltip_text(GTK_WIDGET(d->mode)), label))
        gtk_widget_set_tooltip_text(GTK_WIDGET(d->mode), label);
}
void tio_crt_display_tick(TioCrtDisplay *d, const TioSessionConfig *config, gint64 now)
{
    if (!d) return;
    if (config->timestamps != d->timestamps) {
        d->timestamps = config->timestamps; d->rebuild = d->dirty = TRUE; queue_redraw(d);
    }
    /* Backends may call at 60Hz. Status sampling is bounded to 4Hz and every
     * widget setter is guarded, so an idle session has no layout/label churn. */
    if (d->status_us && now - d->status_us < 250000) return;
    d->status_us = now; tio_serial_frames_sample(&d->frames, now);
    const char *parity = config->parity ? config->parity : "none";
    char p = !strcmp(parity, "odd") ? 'O' : !strcmp(parity, "even") ? 'E' :
        !strcmp(parity, "mark") ? 'M' : !strcmp(parity, "space") ? 'S' : 'N';
    gchar rx[32], tx[32]; rate_text(d->frames.rate[0], rx, sizeof rx); rate_text(d->frames.rate[1], tx, sizeof tx);
    g_free(d->framing);
    d->framing = g_strdup_printf("%s%c%s", config->data_bits ? config->data_bits : "8", p,
        config->stop_bits ? config->stop_bits : "1");
    g_free(d->status_prefix);
    d->status_prefix = g_strdup_printf("%s %s%c%s · RX %s / %" G_GUINT64_FORMAT " B · TX %s / %" G_GUINT64_FORMAT " B",
        config->baud ? config->baud : "115200", config->data_bits ? config->data_bits : "8", p,
        config->stop_bits ? config->stop_bits : "1", rx, d->frames.total[0], tx, d->frames.total[1]);
    update_status(d); translations(d);
}
static void update_status(TioCrtDisplay *d)
{
    if (!d->status_prefix) { gtk_label_set_text(d->status, ""); return; }
    g_autofree gchar *stats = g_strdup_printf("%s · %" G_GUINT64_FORMAT " %s", d->status_prefix,
        d->selected == TIO_DISPLAY_TEXT ? d->frames.text_lines : d->frames.rows, d->tr("lines"));
    guint64 pending = d->selected == TIO_DISPLAY_TEXT
        ? d->frames.text_lines - d->frozen_text_lines : d->frames.buffered_lines;
    g_autofree gchar *status = d->frames.paused
        ? g_strdup_printf("%s · +%" G_GUINT64_FORMAT "%s %s", stats, MIN(pending, (guint64)9999),
            pending > 9999 ? "+" : "", d->tr("new lines")) : g_strdup(stats);
    if (g_strcmp0(gtk_label_get_text(d->status), status)) gtk_label_set_text(d->status, status);
    if (d->telemetry) {
        gchar rx[32], tx[32];
        count_text(d->frames.total[0], rx, sizeof rx); count_text(d->frames.total[1], tx, sizeof tx);
        g_autofree gchar *compact = g_strdup_printf("%s · RX %s · TX %s", d->framing, rx, tx);
        if (g_strcmp0(gtk_label_get_text(d->telemetry), compact)) gtk_label_set_text(d->telemetry, compact);
        if (g_strcmp0(gtk_widget_get_tooltip_text(GTK_WIDGET(d->telemetry)), status))
            gtk_widget_set_tooltip_text(GTK_WIDGET(d->telemetry), status);
    }
}
static void snapshot_bounds(GtkTextView *view, GtkTextIter *start, GtkTextIter *end, gint *top_line)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    GdkRectangle rect; GtkTextIter top;
    gtk_text_view_get_visible_rect(view, &rect);
    gtk_text_view_get_iter_at_location(view, &top, rect.x, rect.y);
    gint offset = gtk_text_iter_get_offset(&top);
    gint from = MAX(0, offset - 4096);
    gtk_text_buffer_get_iter_at_offset(buffer, start, from);
    gtk_text_buffer_get_iter_at_offset(buffer, end, MIN(gtk_text_buffer_get_char_count(buffer), from + SNAPSHOT_CHARS));
    *top_line = gtk_text_iter_get_line(&top) - gtk_text_iter_get_line(start);
}
gchar *tio_crt_display_snapshot_text(GtkTextView *view, gint *top_line)
{
    GtkTextIter start, end; snapshot_bounds(view, &start, &end, top_line);
    return gtk_text_buffer_get_text(gtk_text_view_get_buffer(view), &start, &end, FALSE);
}
