/* SPDX-License-Identifier: GPL-3.0-only */
#include "modbus_ui.h"
#include "modbus.h"
#include "dialog_layout.h"
#include "ui_adaptive_controls.h"
#include "ui_vertical_layout.h"
#include "payload.h"
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#else
#include "ui_language.h"
#endif
typedef struct {
    GtkWidget *window, *run;
    GtkSpinButton *unit, *address, *quantity, *value;
    GtkDropDown *function;
    GtkDropDown *echo_policy;
    GtkWidget *echo_options;
    GtkLabel *echo_hint;
    GtkTextView *output;
    GtkLabel *preview;
    gchar *socket;
    GCancellable *cancel;
} View;
static void free_view(gpointer data)
{
    View *view = data; if (view->cancel) g_cancellable_cancel(view->cancel);
    g_clear_object(&view->cancel); g_free(view->socket); g_free(view);
}
static TioModbusRequest request(View *view)
{
    return (TioModbusRequest){.endpoint = view->socket,
        .unit = (guint8)gtk_spin_button_get_value_as_int(view->unit),
        .address = (guint16)gtk_spin_button_get_value_as_int(view->address),
        .quantity = (guint16)gtk_spin_button_get_value_as_int(view->quantity),
        .value = (guint16)gtk_spin_button_get_value_as_int(view->value),
        .function = (guint8)(gtk_drop_down_get_selected(view->function) + 1),
        .echo_policy = gtk_drop_down_get_selected(view->function) >= 4
            ? gtk_drop_down_get_selected(view->echo_policy) : 0};
}
static void preview(View *view)
{
    TioModbusRequest r = request(view); g_autoptr(GError) error = NULL;
    const char *hints[] = {
        _("Matching write frames are evidence only; the device write is not confirmed."),
        _("A validated matching response confirms the write when local echo is disabled."),
        _("The echoed request is discarded; a second validated response confirms the write.")};
    gtk_widget_set_visible(view->echo_options, r.function >= 5);
    gtk_label_set_text(view->echo_hint, hints[MIN(r.echo_policy, 2)]);
    g_autoptr(GBytes) frame = tio_modbus_frame(&r, &error);
    if (!frame) { gtk_label_set_text(view->preview, error->message); return; }
    gsize length; const guint8 *bytes = g_bytes_get_data(frame, &length);
    g_autoptr(GByteArray) array = g_byte_array_new(); g_byte_array_append(array, bytes, (guint)length);
    g_autofree gchar *text = tio_payload_preview(array); gtk_label_set_text(view->preview, text);
}
static void changed(GtkWidget *widget, gpointer data) { (void)widget; preview(data); }
static void selected(GObject *object, GParamSpec *spec, gpointer data) { (void)object; (void)spec; preview(data); }
static void completed(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; GWeakRef *weak = data; g_autoptr(GObject) window = g_weak_ref_get(weak); g_weak_ref_clear(weak); g_free(weak);
    g_autoptr(GError) error = NULL; g_autofree gchar *text = tio_modbus_request_finish(result, &error);
    if (!window) return;
    View *view = g_object_get_data(window, "modbus-view");
    if (!view) return;
    g_clear_object(&view->cancel);
    /* Hiding keeps the editor reusable. A destroyed window can still have an
     * external reference, but its child controls no longer exist. */
    if (!gtk_window_get_child(GTK_WINDOW(window))) return;
    gtk_widget_set_sensitive(view->run, TRUE);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(view->output), text ? text : error->message, -1);
}
static void run(GtkButton *button, gpointer data)
{
    (void)button; View *view = data; if (view->cancel) return;
    preview(view);
    TioModbusRequest r = request(view); view->cancel = g_cancellable_new();
    gtk_widget_set_sensitive(view->run, FALSE);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(view->output), _("Waiting for Modbus response…"), -1);
    GWeakRef *weak = g_new0(GWeakRef, 1); g_weak_ref_init(weak, view->window);
    tio_modbus_request_async(&r, view->cancel, completed, weak);
}
static GtkSpinButton *spin(GtkWidget *row, const char *label, guint maximum, guint initial)
{
    GtkWidget *field = tio_ui_vertical(4);
    GtkWidget *caption = gtk_label_new(label);
    tio_dialog_wrap(GTK_LABEL(caption));
    gtk_box_append(GTK_BOX(field), caption);
    GtkSpinButton *widget = GTK_SPIN_BUTTON(gtk_spin_button_new_with_range(0, maximum, 1));
    gtk_editable_set_width_chars(GTK_EDITABLE(widget), 5);
    gtk_spin_button_set_value(widget, initial);
    gtk_box_append(GTK_BOX(field), GTK_WIDGET(widget));
    tio_adaptive_wrap_box_append(row, field);
    return widget;
}
GtkWidget *tio_modbus_window(GtkWindow *parent, const char *socket_path)
{
    g_return_val_if_fail(socket_path != NULL && *socket_path != '\0', NULL);
    View *view = g_new0(View, 1); view->socket = g_strdup(socket_path);
    view->window = gtk_window_new(); gtk_window_set_title(GTK_WINDOW(view->window), _("Modbus RTU — current serial session"));
    gtk_window_set_transient_for(GTK_WINDOW(view->window), parent); gtk_window_set_destroy_with_parent(GTK_WINDOW(view->window), TRUE);
    gtk_window_set_modal(GTK_WINDOW(view->window), TRUE); gtk_window_set_default_size(GTK_WINDOW(view->window), 720, 500);
    g_object_set_data_full(G_OBJECT(view->window), "modbus-view", view, free_view);
    GtkWidget *box = tio_ui_vertical(8); tio_dialog_scroll_content(GTK_WINDOW(view->window), box);
    gtk_widget_set_margin_start(box, 12); gtk_widget_set_margin_end(box, 12); gtk_widget_set_margin_top(box, 12); gtk_widget_set_margin_bottom(box, 12);
    GtkWidget *hint = gtk_label_new(_("Addresses are zero-based protocol addresses. Functions 1–4 read; 5–6 write one coil/register. Coil write values are 0 or 1. No automatic retries."));
    gtk_widget_add_css_class(hint, "tio-caption");
    gtk_label_set_wrap(GTK_LABEL(hint), TRUE); gtk_label_set_xalign(GTK_LABEL(hint), 0); gtk_box_append(GTK_BOX(box), hint);
    GtkWidget *card = tio_ui_vertical(9);
    gtk_widget_add_css_class(card, "tio-card");
    gtk_box_append(GTK_BOX(box), card);
    GtkWidget *row = tio_adaptive_wrap_box_new(8);
    const char *functions[] = {_("01 Read coils"), _("02 Read discrete inputs"), _("03 Read holding registers"), _("04 Read input registers"), _("05 Write single coil"), _("06 Write single register"), NULL};
    view->function = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(functions)); gtk_drop_down_set_selected(view->function, 2);
    tio_adaptive_dropdown_configure(view->function, FALSE);
    gtk_widget_set_valign(GTK_WIDGET(view->function), GTK_ALIGN_END);
    gtk_widget_set_hexpand(GTK_WIDGET(view->function), TRUE); tio_adaptive_wrap_box_append(row, GTK_WIDGET(view->function));
    view->unit = spin(row, _("Unit"), 247, 1);
    gtk_box_append(GTK_BOX(card), row);
    row = tio_adaptive_wrap_box_new(6);
    view->address = spin(row, _("Address"), 65535, 0); view->quantity = spin(row, _("Read count"), 2000, 2); view->value = spin(row, _("Write value"), 65535, 0);
    gtk_box_append(GTK_BOX(card), row);
    view->preview = GTK_LABEL(gtk_label_new("")); gtk_label_set_selectable(view->preview, TRUE); tio_dialog_wrap(view->preview);
    gtk_label_set_xalign(view->preview, 0); gtk_widget_add_css_class(GTK_WIDGET(view->preview), "monospace"); gtk_box_append(GTK_BOX(card), GTK_WIDGET(view->preview));
    view->echo_options = tio_ui_vertical(5);
    row = tio_adaptive_wrap_box_new(8);
    tio_adaptive_wrap_box_append(row, gtk_label_new(_("Local echo")));
    const char *echo_labels[] = {_("Unknown"), _("No local echo"), _("Request is echoed"), NULL};
    view->echo_policy = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(echo_labels));
    tio_adaptive_dropdown_configure(view->echo_policy, FALSE);
    gtk_widget_set_hexpand(GTK_WIDGET(view->echo_policy), TRUE);
    tio_adaptive_wrap_box_append(row, GTK_WIDGET(view->echo_policy));
    gtk_box_append(GTK_BOX(view->echo_options), row);
    view->echo_hint = GTK_LABEL(gtk_label_new("")); tio_dialog_wrap(view->echo_hint);
    gtk_label_set_xalign(view->echo_hint, 0); gtk_widget_add_css_class(GTK_WIDGET(view->echo_hint), "tio-caption");
    gtk_box_append(GTK_BOX(view->echo_options), GTK_WIDGET(view->echo_hint));
    gtk_box_append(GTK_BOX(card), view->echo_options);
    view->run = gtk_button_new_with_label(_("Execute request")); gtk_widget_add_css_class(view->run, "suggested-action");
    gtk_widget_set_halign(view->run, GTK_ALIGN_END);
    g_signal_connect(view->run, "clicked", G_CALLBACK(run), view); gtk_box_append(GTK_BOX(box), view->run);
    view->output = GTK_TEXT_VIEW(gtk_text_view_new()); gtk_text_view_set_editable(view->output, FALSE); gtk_text_view_set_monospace(view->output, TRUE);
    gtk_text_view_set_wrap_mode(view->output, GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(view->output, 12); gtk_text_view_set_right_margin(view->output, 12);
    gtk_text_view_set_top_margin(view->output, 10); gtk_text_view_set_bottom_margin(view->output, 10);
    GtkWidget *scroll = gtk_scrolled_window_new(); gtk_widget_set_vexpand(scroll, TRUE); gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(view->output)); gtk_box_append(GTK_BOX(box), scroll);
    GtkSpinButton *spins[] = {view->unit, view->address, view->quantity, view->value};
    for (guint i = 0; i < G_N_ELEMENTS(spins); ++i) g_signal_connect(spins[i], "value-changed", G_CALLBACK(changed), view);
    g_signal_connect(view->function, "notify::selected", G_CALLBACK(selected), view);
    g_signal_connect(view->echo_policy, "notify::selected", G_CALLBACK(selected), view);
    preview(view);
    tio_adaptive_window_clamp_min(GTK_WINDOW(view->window));
    gtk_window_present(GTK_WINDOW(view->window)); return view->window;
}
