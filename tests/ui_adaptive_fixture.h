/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib/gstdio.h>
#include "plugin_ui.h"
#include "analyzer.h"
#include "sequence_ui_types.h"
#include <errno.h>
#include <stdlib.h>
typedef void (*MatrixInspect)(GtkWidget *, const char *, gpointer);
static GtkApplication *matrix_application(void)
{
    static guint sequence;
    g_autofree char *id = g_strdup_printf("io.github.keithxc.tio_gui.matrix.case%u", ++sequence);
    GtkApplication *app = gtk_application_new(id, G_APPLICATION_NON_UNIQUE);
    g_autoptr(GError) error = NULL;
    if (!g_application_register(G_APPLICATION(app), NULL, &error))
        g_error("Could not register GTK matrix instance: %s", error->message);
    return app;
}
static void matrix_spin(guint ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
    while (g_get_monotonic_time() < end) {
        while (g_get_monotonic_time() < end && g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
}
static GtkWidget *matrix_find(GtkWidget *root, const char *id, gboolean menu)
{
    if (!root) return NULL;
    const char *source = g_object_get_data(G_OBJECT(root), "i18n-label");
    const char *label = GTK_IS_BUTTON(root) ? gtk_button_get_label(GTK_BUTTON(root)) :
        GTK_IS_MENU_BUTTON(root) ? gtk_menu_button_get_label(GTK_MENU_BUTTON(root)) :
        GTK_IS_CHECK_BUTTON(root) ? gtk_check_button_get_label(GTK_CHECK_BUTTON(root)) :
        GTK_IS_EXPANDER(root) ? gtk_expander_get_label(GTK_EXPANDER(root)) :
        GTK_IS_LABEL(root) ? gtk_label_get_text(GTK_LABEL(root)) : NULL;
    if ((!menu || GTK_IS_MENU_BUTTON(root)) &&
        (!g_strcmp0(source, id) || !g_strcmp0(gtk_widget_get_name(root), id) || !g_strcmp0(label, _(id)) ||
         !g_strcmp0(gtk_widget_get_tooltip_text(root), _(id)))) return root;
    for (GtkWidget *child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = matrix_find(child, id, menu);
        if (found) return found;
    }
    return NULL;
}
static GtkWidget *matrix_action(GtkWidget *root, const char *op)
{
    if (!root) return NULL;
    if (GTK_IS_BUTTON(root) && !g_strcmp0(g_object_get_data(G_OBJECT(root), "action"), op)) return root;
    for (GtkWidget *child = gtk_widget_get_first_child(root); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = matrix_action(child, op); if (found) return found;
    }
    return NULL;
}
static void matrix_click(GtkWidget *button)
{
    g_assert_true(GTK_IS_BUTTON(button));
    g_assert_true(gtk_widget_get_sensitive(button));
    g_signal_emit_by_name(button, "clicked"); matrix_spin(2);
}
static void matrix_mapped(GtkWidget *root)
{
    g_assert_nonnull(root);
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while ((!gtk_widget_get_mapped(root) || gtk_widget_get_width(root) <= 0 ||
            gtk_widget_get_height(root) <= 0) && g_get_monotonic_time() < deadline) matrix_spin(5);
    g_assert_true(gtk_widget_get_mapped(root));
    g_assert_cmpint(gtk_widget_get_width(root), >, 0);
    g_assert_cmpint(gtk_widget_get_height(root), >, 0);

}
static void matrix_inspect(GtkWidget *root, const char *state, MatrixInspect inspect, gpointer data)
{
    g_assert_true(GTK_IS_NATIVE(root)); matrix_mapped(root); inspect(root, state, data);
}
/* Request the same width as the main matrix cell. GTK retains the production
 * minimum; an oversized dialog must remain observable to the driver's audit. */
static void matrix_dialog(GtkWidget *dialog, GtkWindow *parent, const char *state,
                          MatrixInspect inspect, gpointer data)
{
    g_assert_true(GTK_IS_WINDOW(dialog));
    /* A visible transient can still be awaiting its initial X11 configure.
     * Wait for that allocation before asking the WM for the matrix width. */
    matrix_mapped(dialog);
    int height = gtk_widget_get_height(GTK_WIDGET(parent));
    gtk_window_set_default_size(GTK_WINDOW(dialog), gtk_widget_get_width(GTK_WIDGET(parent)), height);
    matrix_inspect(dialog, state, inspect, data);
}
static void matrix_record_modbus(GtkWidget *owner)
{
    /* Slave 1, read ten holding registers at address zero; CRC16 LE C5 CD.
     * Seed the transport owner, never the analyzer window: the production
     * open handler must attach the correct tab's retained frames itself. */
    static const guint8 frame[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x0A, 0xC5, 0xCD};
    g_assert_true(GTK_IS_WIDGET(owner));
    tio_analyzer_record_frame(owner, TRUE, frame, sizeof(frame), g_get_monotonic_time());
}
static GtkWidget *matrix_binary_result(GtkWidget *root)
{
    if (GTK_IS_LABEL(root) && strstr(gtk_label_get_text(GTK_LABEL(root)),
                                    "01 03 00 00 00 0A C5 CD\n")) return root;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *found = matrix_binary_result(c);
        if (found) return found;
    }
    return NULL;
}
static void matrix_reveal_classification(GtkWidget *result, const char *classification)
{
    /* Mapped labels can still be entirely below an outer scroll viewport.
     * Reveal the classification's actual Pango rows before the render audit. */
    const char *text = gtk_label_get_text(GTK_LABEL(result));
    const char *match = strstr(text, classification);
    g_assert_nonnull(match);
    /* The match is delimited by newlines, so use the first and last UTF-8
     * codepoints of the classification itself as Pango byte indices. */
    int begin = (int)(match + 1 - text);
    int end = (int)(g_utf8_prev_char(match + strlen(classification) - 1) - text);
    for (GtkWidget *p = gtk_widget_get_parent(result); p; p = gtk_widget_get_parent(p)) {
        if (!GTK_IS_SCROLLED_WINDOW(p)) continue;
        GtkWidget *viewport = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(p));
        GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p));
        const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
        unsigned visible_samples = 0;
        double top, bottom;
        do {
            matrix_spin(20);
            int x, y;
            PangoRectangle first, last;
            gtk_label_get_layout_offsets(GTK_LABEL(result), &x, &y);
            PangoLayout *layout = gtk_label_get_layout(GTK_LABEL(result));
            pango_layout_index_to_pos(layout, begin, &first);
            pango_layout_index_to_pos(layout, end, &last);
            graphene_rect_t bounds;
            g_assert_true(gtk_widget_compute_bounds(result, viewport, &bounds));
            top = bounds.origin.y + y + (double)first.y / PANGO_SCALE;
            bottom = bounds.origin.y + y + (double)(last.y + last.height) / PANGO_SCALE;
            double height = gtk_widget_get_height(viewport);
            if (top >= -.5 && bottom <= height + .5) {
                if (++visible_samples >= 2) break;
            } else {
                /* Expansion can reflow after the first adjustment. Recenter
                 * from the current allocation before checking another frame. */
                visible_samples = 0;
                gtk_adjustment_set_value(a, gtk_adjustment_get_value(a) + (top + bottom - height) / 2);
            }
        } while (g_get_monotonic_time() < deadline);
        g_assert_cmpfloat(top, >=, -.5);
        g_assert_cmpfloat(bottom, <=, gtk_widget_get_height(viewport) + .5);
    }
}
static void matrix_analyzer(GtkWidget *dialog, GtkWindow *window, MatrixInspect inspect, gpointer data)
{
    matrix_dialog(dialog, window, "analyzer", inspect, data);
    GtkWidget *expander = matrix_find(dialog, "Binary frame inspector", FALSE);
    g_assert_true(GTK_IS_EXPANDER(expander));
    g_assert_cmpstr(gtk_expander_get_label(GTK_EXPANDER(expander)), ==, _("Binary frame inspector"));
    gtk_expander_set_expanded(GTK_EXPANDER(expander), TRUE);
    GtkWidget *panel = gtk_expander_get_child(GTK_EXPANDER(expander));
    matrix_mapped(panel);
    /* Exercise the actual selection action, including when other retained
     * traffic predates this known frame. No result text is injected by QA. */
    matrix_click(matrix_find(panel, "Inspect latest frame", FALSE));
    GtkWidget *result = matrix_binary_result(panel);
    g_assert_true(GTK_IS_LABEL(result));
    matrix_mapped(result);
    g_assert_true(gtk_label_get_selectable(GTK_LABEL(result)));
    g_autofree char *classification = g_strdup_printf("\n%s\n", _("Plausible Modbus RTU · CRC valid"));
    g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(result)), classification));
    matrix_reveal_classification(result, classification);
    /* Inspect the expanded real dialog through the same clipping and width
     * gate as every other state, including every locale/theme/font/width. */
    matrix_dialog(dialog, window, "analyzer-binary-inspector", inspect, data);
    g_assert_true(gtk_expander_get_expanded(GTK_EXPANDER(expander)));
    g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(result)), classification));
}
static void matrix_modbus_modes(GtkWidget *root, GtkWindow *window, MatrixInspect inspect, gpointer data)
{
    GtkWidget *function = NULL; GQueue queue = G_QUEUE_INIT; g_queue_push_tail(&queue, root);
    while (!g_queue_is_empty(&queue)) {
        GtkWidget *w = g_queue_pop_head(&queue);
        if (GTK_IS_DROP_DOWN(w) && g_list_model_get_n_items(gtk_drop_down_get_model(GTK_DROP_DOWN(w))) == 6)
            function = w;
        for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c)) g_queue_push_tail(&queue, c);
    }
    g_assert_nonnull(function);
    for (guint i = 0; i < 6; ++i) {
        gtk_drop_down_set_selected(GTK_DROP_DOWN(function), i);
        g_autofree char *state = g_strdup_printf("modbus-function-%02u", i + 1);
        matrix_dialog(root, window, state, inspect, data);
    }
}

static GtkWidget *matrix_open_menu(GtkWidget *menu)
{
    g_assert_true(GTK_IS_MENU_BUTTON(menu));
    GtkWidget *anchor_pop = gtk_widget_get_ancestor(menu, GTK_TYPE_POPOVER);
    if (anchor_pop && !gtk_widget_get_mapped(anchor_pop)) {
        GtkWidget *anchor = gtk_widget_get_parent(anchor_pop);
        g_assert_true(GTK_IS_MENU_BUTTON(anchor));
        matrix_open_menu(anchor);
    }
    gtk_menu_button_popup(GTK_MENU_BUTTON(menu));
    GtkWidget *popover = GTK_WIDGET(gtk_menu_button_get_popover(GTK_MENU_BUTTON(menu)));
    g_assert_nonnull(popover); matrix_mapped(popover); return popover;
}
static void matrix_close_popup(GtkWidget *root)
{
    if (GTK_IS_POPOVER(root)) gtk_popover_popdown(GTK_POPOVER(root));
    else if (GTK_IS_WINDOW(root)) gtk_window_destroy(GTK_WINDOW(root));
    else g_assert_not_reached();
    matrix_spin(2);
}
static GtkWidget *matrix_transient(GtkWindow *parent, const char *key)
{
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    do {
        GListModel *windows = gtk_window_get_toplevels();
        for (guint i = 0; i < g_list_model_get_n_items(windows); ++i) {
            g_autoptr(GtkWindow) window = g_list_model_get_item(windows, i);
            if (gtk_window_get_transient_for(window) == parent && gtk_widget_get_visible(GTK_WIDGET(window)) &&
                (!key || g_object_get_data(G_OBJECT(window), key))) return GTK_WIDGET(window);
        }
        matrix_spin(5);
    } while (g_get_monotonic_time() < deadline);
    g_error("Required production dialog did not open (%s)", key ? key : "transient");
    return NULL;
}
static int matrix_pty(void)
{
    int master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    g_assert_cmpint(master, >=, 0); g_assert_cmpint(grantpt(master), ==, 0);
    g_assert_cmpint(unlockpt(master), ==, 0); g_assert_nonnull(ptsname(master)); return master;
}
/* The isolated PTY supplies the same deterministic serial byte stream in all
 * languages. The marker is checked in the actual terminal receive buffer. */
static const char matrix_banner[] =
    "[board] diagnostics ready\r\n"
    "[uart] USART2 initialized at 115200 8N1\r\n"
    "[i2c] sensor 0x48 online\r\n"
    "[adc] input=3.298V  temperature=23.5C\r\n"
    "[rtos] idle=94.2%  free heap=18240B\r\n"
    "[board] waiting for command\r\n";

static void matrix_write(int master, const char *text)
{
    gsize sent = 0, length = strlen(text);
    const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (sent < length && g_get_monotonic_time() < deadline) {
        ssize_t n = write(master, text + sent, length - sent);
        if (n > 0) sent += (gsize)n;
        else if (n < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)
            g_error("PTY write: %s", g_strerror(errno));
        if (sent < length) matrix_spin(2);
    }
    g_assert_cmpuint(sent, ==, length);
}
static gboolean matrix_buffer_contains(GtkTextView *view, const char *needle)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view); GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    g_autofree char *text = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
    return strstr(text, needle) != NULL;
}
static GtkWidget *matrix_class(GtkWidget *root, const char *css)
{
    if (gtk_widget_has_css_class(root, css)) return root;
    for (GtkWidget *c = gtk_widget_get_first_child(root); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *match = matrix_class(c, css);
        if (match) return match;
    }
    return NULL;
}

static void matrix_folded(GtkWindow *window, MatrixInspect inspect, gpointer data)
{
    const char *menus[] = {"tio-lines-options", "tio-timed", "tio-hex-options"};
    for (size_t i = 0; i < G_N_ELEMENTS(menus); ++i) {
        g_print("MATRIX_OPEN %s\n", menus[i]);
        GtkWidget *menu = matrix_class(GTK_WIDGET(window), menus[i]);
        g_assert_true(GTK_IS_MENU_BUTTON(menu));
        GtkWidget *popup = matrix_open_menu(menu);
        matrix_inspect(popup, menus[i], inspect, data);
        matrix_close_popup(popup);
        GtkWidget *outer = gtk_widget_get_ancestor(menu, GTK_TYPE_POPOVER);
        if (outer) gtk_popover_popdown(GTK_POPOVER(outer));
    }
}

static void matrix_deck(GtkWidget *page, GtkWindow *window, MatrixInspect inspect, gpointer data)
{
    GtkWidget *root = g_object_get_data(G_OBJECT(page), "tio-command-deck");
    g_assert_nonnull(root);
    TioDeck *deck = g_object_get_data(G_OBJECT(root), "tio-deck");
    GtkWidget *commands = matrix_class(GTK_WIDGET(window), "tio-commands-toggle");
    g_assert_true(GTK_IS_TOGGLE_BUTTON(commands));
    g_assert_false(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(commands)));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(commands), TRUE);
    matrix_mapped(root);
    matrix_inspect(GTK_WIDGET(window), "quick-deck", inspect, data);
    GtkWidget *menu = gtk_widget_get_parent(deck->manage);
    if (GTK_IS_MENU_BUTTON(menu)) {
        matrix_open_menu(menu);
    } else {
        matrix_click(matrix_find(deck->controls, "Command groups", FALSE));
    }
    matrix_inspect(deck->manage, "command-groups", inspect, data);
    matrix_close_popup(deck->manage);
    if (GTK_IS_MENU_BUTTON(deck->add)) matrix_open_menu(deck->add);
    else matrix_click(deck->add);
    matrix_inspect(deck->editor, "command-editor", inspect, data);
    matrix_click(matrix_action(deck->editor, "cancel"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(commands), FALSE);
}

static void matrix_tools(GtkWindow *window, GtkWidget *caption, const char *rename_key,
                         MatrixInspect inspect, gpointer data)
{
    GtkWidget *tools = matrix_find(GTK_WIDGET(window), "Tools", TRUE);
    const char *labels[] = {"Compare sessions…", "Custom highlight rules…"};
    const char *keys[] = {"session-compare", "highlight-editor"};
    for (guint i = 0; i < G_N_ELEMENTS(labels); ++i) {
        GtkWidget *popover = matrix_open_menu(tools);
        GtkWidget *button = matrix_find(popover, labels[i], FALSE);
        matrix_click(button);
        matrix_close_popup(popover);
        GtkWidget *dialog = matrix_transient(window, keys[i]);
        matrix_dialog(dialog, window, keys[i], inspect, data);
        matrix_close_popup(dialog);
    }
    g_autoptr(GListModel) controllers = gtk_widget_observe_controllers(caption);
    for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        g_autoptr(GObject) controller = g_list_model_get_item(controllers, i);
        if (GTK_IS_GESTURE_CLICK(controller) &&
            (gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(controller)) == GDK_BUTTON_SECONDARY ||
             gtk_gesture_single_get_button(GTK_GESTURE_SINGLE(controller)) == 0)) {
            g_signal_emit_by_name(controller, "pressed", 2, 1., 1.);
            break;
        }
    }
    GtkWidget *rename = matrix_transient(window, rename_key);
    matrix_dialog(rename, window, "rename-session", inspect, data); matrix_close_popup(rename);
}

static void matrix_sequence(GtkWidget *dialog, GtkWindow *window, MatrixInspect inspect, gpointer data)
{
    SequenceEditor *editor = g_object_get_data(G_OBJECT(dialog), "sequence-editor");
    g_assert_nonnull(editor); g_assert_cmpuint(editor->rows->len, >, 0);
    SequenceRow *row = g_ptr_array_index(editor->rows, 0);
    gtk_editable_set_text(GTK_EDITABLE(row->payload), "status");
    gtk_editable_set_text(GTK_EDITABLE(row->expect), "OK");
    gtk_drop_down_set_selected(row->expect_mode, 1);
    matrix_dialog(dialog, window, "sequences-expect", inspect, data);
    g_assert_true(gtk_widget_get_mapped(GTK_WIDGET(row->expect)));
}

static void matrix_plugin(GtkWidget *analyzer, GtkWindow *window, MatrixInspect inspect, gpointer data)
{
    GtkWidget *plugin = tio_plugin_window(GTK_WINDOW(analyzer), "temperature=23.5");
    matrix_dialog(plugin, window, "analysis-plugin", inspect, data);
    matrix_close_popup(plugin);
}
#include "ui_adaptive_telemetry.h"
#include "ui_adaptive_update.h"
#include "ui_adaptive_wave15.h"
#include "ui_adaptive_wave15_rotation.h"
#include "ui_adaptive_wave15_semantic.h"
#include "ui_adaptive_wave15_profiles.h"
