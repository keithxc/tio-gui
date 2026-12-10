/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "desktop_internal.h"

GtkAdjustment *terminal_adjustment(TioTab *tab)
{
    return gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tab->terminal));
}

static gboolean terminal_at_bottom(TioTab *tab)
{
    GtkAdjustment *adjustment = terminal_adjustment(tab);
    if (adjustment == NULL) {
        return TRUE;
    }
    double value = gtk_adjustment_get_value(adjustment);
    double upper = gtk_adjustment_get_upper(adjustment);
    double page = gtk_adjustment_get_page_size(adjustment);
    return value >= upper - page - 0.5;
}

static void scroll_terminal_to_bottom(TioTab *tab)
{
    GtkAdjustment *adjustment = terminal_adjustment(tab);
    if (adjustment == NULL) {
        return;
    }
    gtk_adjustment_set_value(adjustment,
                             gtk_adjustment_get_upper(adjustment) -
                                 gtk_adjustment_get_page_size(adjustment));
}

void update_scroll_button(TioTab *tab)
{
    update_highlight_cursor(tab);
    gboolean highlight = gtk_check_button_get_active(tab->highlight_toggle);
    gboolean pending = highlight ? tab->highlight_pending : tab->pending_output;
    gboolean follow = highlight ? tab->highlight_follow : tab->follow_output;
    tio_ui_set_button_label_if_changed(tab->scroll_bottom_button,
                                       pending ? _("New output ↓") : _("Back to bottom ↓"));
    if (gtk_widget_get_visible(GTK_WIDGET(tab->scroll_bottom_button)) != !follow)
        gtk_widget_set_visible(GTK_WIDGET(tab->scroll_bottom_button), !follow);
}

void on_terminal_scrolled(GtkAdjustment *adjustment, gpointer user_data)
{
    (void)adjustment;
    TioTab *tab = user_data;

    gboolean at_bottom = terminal_at_bottom(tab);
    if (at_bottom && vte_terminal_get_has_selection(tab->terminal)) {
        vte_terminal_unselect_all(tab->terminal);
    }
    if (at_bottom == tab->follow_output) {
        return;
    }
    tab->follow_output = at_bottom;
    if (at_bottom) {
        tab->pending_output = FALSE;
    }
    update_scroll_button(tab);
}

void on_terminal_content_changed(GtkAdjustment *adjustment, gpointer user_data)
{
    (void)adjustment;
    TioTab *tab = user_data;

    if (vte_terminal_get_has_selection(tab->terminal)) {
        tab->follow_output = FALSE;
    }
    if (tab->follow_output) {
        scroll_terminal_to_bottom(tab);
        return;
    }
    if (!tab->pending_output) {
        tab->pending_output = TRUE;
        update_scroll_button(tab);
    }
}

void on_scroll_bottom_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    TioTab *tab = user_data;

    if (gtk_check_button_get_active(tab->highlight_toggle)) {
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(tab->highlight_view);
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(buffer, &end);
        gtk_text_buffer_place_cursor(buffer, &end);
        tab->highlight_follow = TRUE;
        tab->highlight_pending = FALSE;
        scroll_highlight_to_bottom(tab);
        update_scroll_button(tab);
        return;
    }
    vte_terminal_unselect_all(tab->terminal);
    scroll_terminal_to_bottom(tab);
    tab->follow_output = TRUE;
    tab->pending_output = FALSE;
    update_scroll_button(tab);
}

void on_terminal_selection_changed(VteTerminal *terminal, gpointer user_data)
{
    TioTab *tab = user_data;
    tab->follow_output = !vte_terminal_get_has_selection(terminal) && terminal_at_bottom(tab);
    update_scroll_button(tab);
}

void on_highlight_scrolled(GtkAdjustment *adjustment, gpointer user_data)
{
    TioTab *tab = user_data;
    /* GtkTextView also changes the adjustment while validating/reflowing
       text. Only an input event is allowed to turn following off. */
    if (tab->highlight_adjusting) return;
    gboolean at_bottom = gtk_adjustment_get_value(adjustment) >=
        gtk_adjustment_get_upper(adjustment) - gtk_adjustment_get_page_size(adjustment) - 0.5;
    if (tab->highlight_pointer_down) {
        if (tab->highlight_follow && !at_bottom) {
            tab->highlight_follow = FALSE;
            update_scroll_button(tab);
        }
        return;
    }
    if (tab->highlight_follow) return;
    tab->highlight_follow = at_bottom;
    if (tab->highlight_follow) {
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(tab->highlight_view);
        if (gtk_text_buffer_get_has_selection(buffer)) {
            GtkTextIter end;
            gtk_text_buffer_get_end_iter(buffer, &end);
            gtk_text_buffer_place_cursor(buffer, &end);
        }
        tab->highlight_pending = FALSE;
    }
    update_scroll_button(tab);
}

void stop_highlight_scroll(TioTab *tab)
{
    if (tab->highlight_scroll_tick)
        gtk_widget_remove_tick_callback(GTK_WIDGET(tab->highlight_view), tab->highlight_scroll_tick);
    tab->highlight_scroll_tick = 0;
    tab->highlight_scroll_time = 0;
    tab->highlight_scroll_velocity = 0;
}

static gboolean animate_highlight_scroll(GtkWidget *widget, GdkFrameClock *clock,
                                         gpointer data)
{
    (void)widget;
    TioTab *tab = data;
    if (!tab->highlight_follow || tab->highlight_pointer_down ||
        gtk_text_buffer_get_has_selection(gtk_text_view_get_buffer(tab->highlight_view))) {
        tab->highlight_scroll_tick = 0;
        tab->highlight_scroll_time = 0;
        tab->highlight_scroll_velocity = 0;
        return G_SOURCE_REMOVE;
    }
    GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tab->highlight_view));
    double target = MAX(0.0, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a));
    double current = tab->highlight_scroll_position;
    if (target <= current) {
        tab->highlight_scroll_position = target;
        tab->highlight_adjusting = TRUE; gtk_adjustment_set_value(a, target); tab->highlight_adjusting = FALSE;
        tab->highlight_scroll_tick = 0; tab->highlight_scroll_time = 0; tab->highlight_scroll_velocity = 0;
        return G_SOURCE_REMOVE;
    }
    gint64 now = gdk_frame_clock_get_frame_time(clock);
    double dt = tab->highlight_scroll_time ? (now - tab->highlight_scroll_time) / 1000000.0 : 1.0 / 60.0;
    tab->highlight_scroll_time = now;
    dt = CLAMP(dt, 0.001, 0.05);
    /* Critically damped motion preserves velocity when packets retarget it.
       Integrate the spring analytically, using elapsed frame time. */
    double distance = target - current;
    double page = MAX(1.0, gtk_adjustment_get_page_size(a));
    if (distance > page) {
        /* Skip distant history on floods; animate the final screen only. */
        current = target - page;
        distance = page;
        tab->highlight_scroll_velocity = 0;
    }
    const double omega = 32.0;
    double error = -distance;
    double coefficient = tab->highlight_scroll_velocity + omega * error;
    double decay = exp(-omega * dt);
    double next = target + (error + coefficient * dt) * decay;
    tab->highlight_scroll_velocity = (tab->highlight_scroll_velocity - omega * coefficient * dt) * decay;
    next = CLAMP(next, current, target);
    /* GtkTextView anchors layout on integral logical pixel offsets. Keep its
       adjustment on that grid so validation cannot round a frame backwards. */
    tab->highlight_scroll_position = next;
    gboolean done = target - next <= 0.25;
    next = MIN(target, round(next));
    if (done) next = target;
    tab->highlight_adjusting = TRUE;
    gtk_adjustment_set_value(a, next);
    tab->highlight_adjusting = FALSE;
    if (done) {
        tab->highlight_scroll_tick = 0;
        tab->highlight_scroll_time = 0;
        tab->highlight_scroll_velocity = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

/* Read-only GtkTextView does not blink its caret itself. Toggle the native
 * caret without making the log editable or inserting synthetic characters. */
void update_highlight_cursor(TioTab *tab)
{
    if (!tab->highlight_view || !tab->highlighter) return;
    GtkWidget *view = GTK_WIDGET(tab->highlight_view);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(tab->highlight_view);
    GtkTextIter cursor, current;
    gboolean visible = gtk_widget_get_mapped(view) && gtk_widget_has_focus(view) &&
        tab->highlight_follow && !tab->highlight_pointer_down &&
        !gtk_text_buffer_get_has_selection(buffer) &&
        tio_highlighter_cursor(tab->highlighter, &cursor);
    if (visible) {
        gtk_text_buffer_get_iter_at_mark(buffer, &current, gtk_text_buffer_get_insert(buffer));
        if (!gtk_text_iter_equal(&current, &cursor))
            gtk_text_buffer_place_cursor(buffer, &cursor);
    }
    gtk_text_view_set_cursor_visible(tab->highlight_view, visible && tab->highlight_cursor_on);
}

static gboolean blink_highlight_cursor(gpointer data)
{
    TioTab *tab = data;
    tab->highlight_cursor_on = !tab->highlight_cursor_on;
    update_highlight_cursor(tab);
    return G_SOURCE_CONTINUE;
}

void on_highlight_focus_changed(GObject *object, GParamSpec *pspec, gpointer data)
{
    (void)object; (void)pspec;
    TioTab *tab = data;
    tab->highlight_cursor_on = TRUE;
    update_highlight_cursor(tab);
}

void on_highlight_unmap(GtkWidget *widget, gpointer data)
{
    (void)widget;
    stop_highlight_scroll(data);
    TioTab *tab = data;
    g_clear_handle_id(&tab->highlight_cursor_timer, g_source_remove);
    gtk_text_view_set_cursor_visible(tab->highlight_view, FALSE);
}

void on_highlight_map(GtkWidget *widget, gpointer data)
{
    TioTab *tab = data;
    tab->highlight_cursor_on = TRUE;
    if (!tab->highlight_cursor_timer) {
        gint period = 1000;
        g_object_get(gtk_widget_get_settings(widget), "gtk-cursor-blink-time", &period, NULL);
        tab->highlight_cursor_timer = g_timeout_add((guint)MAX(100, period / 2), blink_highlight_cursor, tab);
    }
    update_highlight_cursor(tab);
    if (tab->highlight_follow) scroll_highlight_to_bottom(tab);
}

void scroll_highlight_to_bottom(TioTab *tab)
{
    if (tab->highlight_adjusting) return;
    tab->highlight_adjusting = TRUE;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(tab->highlight_view);
    GtkTextIter end;
    GdkRectangle location;
    gtk_text_buffer_get_end_iter(buffer, &end);
    gtk_text_view_get_iter_location(tab->highlight_view, &end, &location);
    GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tab->highlight_view));
    double target = MAX(0.0, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a));
    /* Hidden views need no animation. Shrinking/clearing history must not
       leave an obsolete destination or animate backwards through old text. */
    if (!gtk_widget_get_mapped(GTK_WIDGET(tab->highlight_view)) ||
        target <= gtk_adjustment_get_value(a)) {
        stop_highlight_scroll(tab);
        gtk_adjustment_set_value(a, target);
    } else if (!tab->highlight_scroll_tick) {
        tab->highlight_scroll_position = gtk_adjustment_get_value(a);
        tab->highlight_scroll_time = 0;
        tab->highlight_scroll_tick = gtk_widget_add_tick_callback(
            GTK_WIDGET(tab->highlight_view), animate_highlight_scroll, tab, NULL);
    }
    tab->highlight_adjusting = FALSE;
}

gboolean on_console_zoom(GtkEventControllerScroll *controller, double dx,
                                double dy, gpointer data)
{
    (void)dx;
    if (!(gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(controller)) & GDK_CONTROL_MASK))
        return FALSE;
    TioTab *tab = data;
    if (dy == 0) return TRUE;
    guint size = (guint)CLAMP((gint)tab->app->settings.font_size + (dy < 0 ? 1 : -1), 6, 40);
    if (size == tab->app->settings.font_size) return TRUE;
    tab->app->settings.font_size = size;
    apply_console_fonts(tab->app);
    g_autoptr(GError) error = NULL;
    if (!tio_settings_save(&tab->app->settings, &error)) set_status(tab, error->message);
    return TRUE;
}

gboolean on_highlight_wheel(GtkEventControllerScroll *controller, double dx,
                                   double dy, gpointer user_data)
{
    (void)controller;
    (void)dx;
    TioTab *tab = user_data;
    if (dy < 0) {
        tab->highlight_follow = FALSE;
        stop_highlight_scroll(tab);
        update_scroll_button(tab);
    }
    return FALSE;
}

void on_highlight_pointer_pressed(GtkGestureClick *gesture, int n_press,
                                         double x, double y, gpointer user_data)
{
    (void)gesture; (void)n_press; (void)x; (void)y;
    TioTab *tab = user_data;
    tab->highlight_pointer_down = TRUE;
    stop_highlight_scroll(tab);
}

void on_highlight_pointer_released(GtkGestureClick *gesture, int n_press,
                                          double x, double y, gpointer user_data)
{
    (void)gesture; (void)n_press; (void)x; (void)y;
    TioTab *tab = user_data;
    tab->highlight_pointer_down = FALSE;
    if (!gtk_text_buffer_get_has_selection(gtk_text_view_get_buffer(tab->highlight_view))) {
        GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tab->highlight_view));
        if (tab->highlight_follow) scroll_highlight_to_bottom(tab);
        else on_highlight_scrolled(a, tab);
    }
}

void on_highlight_pointer_stopped(GtkGestureClick *gesture, gpointer user_data)
{
    on_highlight_pointer_released(gesture, 0, 0, 0, user_data);
}

void on_highlight_content_changed(GtkAdjustment *adjustment, gpointer user_data)
{
    (void)adjustment;
    TioTab *tab = user_data;
    if (gtk_text_buffer_get_has_selection(gtk_text_view_get_buffer(tab->highlight_view))) {
        tab->highlight_follow = FALSE;
    }
    if (tab->highlight_follow && !tab->highlight_pointer_down) {
        scroll_highlight_to_bottom(tab);
    }
    update_scroll_button(tab);
}

void on_highlight_selection_changed(GObject *buffer, GParamSpec *pspec, gpointer user_data)
{
    (void)buffer;
    (void)pspec;
    TioTab *tab = user_data;
    gboolean selected = gtk_text_buffer_get_has_selection(GTK_TEXT_BUFFER(buffer));
    if (selected == tab->highlight_selected) {
        return;
    }
    tab->highlight_selected = selected;
    if (selected) {
        tab->highlight_follow = FALSE;
        stop_highlight_scroll(tab);
        update_scroll_button(tab);
    } else {
        on_highlight_scrolled(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(tab->highlight_view)), tab);
    }
}

gboolean on_log_return_pressed(GtkEventControllerKey *controller, guint keyval,
                                      guint keycode, GdkModifierType state, gpointer user_data)
{
    (void)controller;
    (void)keycode;
    if ((keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) &&
        !(state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK | GDK_SHIFT_MASK))) {
        on_scroll_bottom_clicked(NULL, user_data);
    }
    /* Continue normal VTE input / send-entry activation after resuming. */
    return FALSE;
}

/* Let VTE encode keyboard events, including control keys, terminal escape
   sequences and input-method commits. The text view remains selection-only. */
gboolean on_highlight_key_pressed(GtkEventControllerKey *controller, guint keyval,
                                         guint keycode, GdkModifierType state, gpointer user_data)
{
    TioTab *tab = user_data;
    guint lower = gdk_keyval_to_lower(keyval);
    gboolean ctrl = (state & GDK_CONTROL_MASK) != 0;
    gboolean shift = (state & GDK_SHIFT_MASK) != 0;
    /* Keep application shortcuts available before forwarding terminal input. */
    if (keyval == GDK_KEY_F5 || keyval == GDK_KEY_F6 ||
        (ctrl && shift && (lower == GDK_KEY_c || lower == GDK_KEY_v ||
                           lower == GDK_KEY_f || lower == GDK_KEY_l)) ||
        (ctrl && (lower == GDK_KEY_t || lower == GDK_KEY_w ||
                  keyval == GDK_KEY_Page_Up || keyval == GDK_KEY_Page_Down))) {
        return FALSE;
    }
    on_log_return_pressed(controller, keyval, keycode, state, tab);
    tab->highlight_cursor_on = TRUE;
    update_highlight_cursor(tab);
    gtk_event_controller_key_forward(controller, GTK_WIDGET(tab->terminal));
    return TRUE;
}

void on_highlight_key_released(GtkEventControllerKey *controller, guint keyval,
                                      guint keycode, GdkModifierType state, gpointer user_data)
{
    (void)keyval;
    (void)keycode;
    (void)state;
    TioTab *tab = user_data;
    gtk_event_controller_key_forward(controller, GTK_WIDGET(tab->terminal));
}

/* ---------------------------------------------------------- quick buttons */
