/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_composer.h"
#include <string.h>
typedef struct {
    TioComposerReady ready;
    GBytes *sent;
    guint64 token;
    guint probes, histories, sends;
    gboolean accept, synchronous;
    GPtrArray *items;
    char *status;
    GtkWidget *page;
} Backend;
typedef struct {
    Backend b;
    GtkWidget *page;
    GtkEntry *entry;
    GtkDropDown *ending;
    GtkButton *send, *auto_send;
    GtkSpinButton *interval, *limit;
    GtkLabel *preview, *counts;
    GtkMenuButton *hex_options;
    GtkEventController *keys;
} Fixture;
static TioComposerReady probe(gpointer data) { Backend *b = data; ++b->probes; return b->ready; }
static gboolean send(GBytes *bytes, guint64 token, gpointer data, GError **error)
{
    Backend *b = data; ++b->sends;
    g_clear_pointer(&b->sent, g_bytes_unref); b->sent = g_bytes_ref(bytes); b->token = token;
    if (!b->accept) g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Queue rejected");
    if (b->synchronous) tio_composer_complete(b->page, token, b->accept);
    return b->accept;
}
static void history(const char *text, gpointer data)
{ Backend *b = data; ++b->histories; g_ptr_array_add(b->items, g_strdup(text)); }
static GPtrArray *items(gpointer data) { return ((Backend *)data)->items; }
static const char *translate(const char *id) { return id; }
static void status(const char *message, gpointer data)
{ Backend *b = data; g_free(b->status); b->status = g_strdup(message); }
static void spin(guint ms)
{
    gint64 end = g_get_monotonic_time() + ms * 1000;
    do { while (g_main_context_iteration(NULL, FALSE)) {} g_usleep(1000); }
    while (g_get_monotonic_time() < end);
}
static void find_controls(Fixture *f, GtkWidget *root)
{
    if (GTK_IS_MENU_BUTTON(root) && gtk_widget_has_css_class(root, "tio-hex-options")) f->hex_options = GTK_MENU_BUTTON(root);
    if (GTK_IS_BUTTON(root) && !g_strcmp0(gtk_button_get_label(GTK_BUTTON(root)), "Auto")) f->auto_send = GTK_BUTTON(root);
    if (GTK_IS_SPIN_BUTTON(root)) {
        GtkAdjustment *a = gtk_spin_button_get_adjustment(GTK_SPIN_BUTTON(root));
        if (gtk_adjustment_get_lower(a) == 100) f->interval = GTK_SPIN_BUTTON(root);
        else f->limit = GTK_SPIN_BUTTON(root);
    }
    if (GTK_IS_LABEL(root)) {
        const char *text = gtk_label_get_text(GTK_LABEL(root));
        if (g_str_has_prefix(text, "Preview:")) f->preview = GTK_LABEL(root);
        if (g_str_has_prefix(text, "#")) f->counts = GTK_LABEL(root);
    }
    for (GtkWidget *w = gtk_widget_get_first_child(root); w; w = gtk_widget_get_next_sibling(w)) find_controls(f, w);
}
static void init_presets(Fixture *f, gboolean clear, guint mode, guint *interval, guint *count)
{
    memset(f, 0, sizeof *f);
    f->b = (Backend){.ready=TIO_COMPOSER_READY, .accept=TRUE, .items=g_ptr_array_new_with_free_func(g_free)};
    f->page = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0)); f->b.page = f->page;
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0); gtk_box_append(GTK_BOX(f->page), row);
    f->entry = GTK_ENTRY(gtk_entry_new()); gtk_box_append(GTK_BOX(row), GTK_WIDGET(f->entry));
    const char *endings[] = {"None", "LF", "CR", "CRLF", NULL};
    f->ending = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(endings)); gtk_box_append(GTK_BOX(row), GTK_WIDGET(f->ending));
    f->send = GTK_BUTTON(gtk_button_new()); gtk_box_append(GTK_BOX(row), GTK_WIDGET(f->send));
    TioComposerBackend api = {.probe=probe, .send=send, .history=history, .history_items=items,
        .translate=translate, .user=&f->b, .initial_mode=mode, .clear_on_send=clear, .status=status,
        .timed_interval_ms=interval, .timed_count=count};
    tio_composer_attach(f->page, f->page, f->entry, f->ending, f->send, &api);
    find_controls(f, f->page);
    g_assert_nonnull(f->auto_send); g_assert_nonnull(f->preview); g_assert_nonnull(f->counts);
    g_assert_nonnull(f->hex_options);
    g_assert_nonnull(f->interval); g_assert_nonnull(f->limit);
    GListModel *controllers = gtk_widget_observe_controllers(GTK_WIDGET(f->entry));
    for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
        GObject *item = g_list_model_get_item(controllers, i);
        if (GTK_IS_EVENT_CONTROLLER_KEY(item) && gtk_event_controller_get_propagation_phase(GTK_EVENT_CONTROLLER(item)) == GTK_PHASE_CAPTURE)
            f->keys = GTK_EVENT_CONTROLLER(item);
        else g_object_unref(item);
    }
    g_object_unref(controllers); g_assert_nonnull(f->keys);
}
static void init(Fixture *f, gboolean clear, guint mode)
{ init_presets(f, clear, mode, NULL, NULL); }
static void finish(Fixture *f)
{
    tio_composer_shutdown(f->page); g_object_unref(f->page); g_object_unref(f->keys);
    g_clear_pointer(&f->b.sent, g_bytes_unref); g_ptr_array_unref(f->b.items); g_free(f->b.status);
}
static void sent(Fixture *f, const void *value, gsize length)
{
    g_assert_nonnull(f->b.sent);
    gsize actual; const void *data = g_bytes_get_data(f->b.sent, &actual);
    g_assert_cmpmem(data, actual, value, length);
}
static void key(Fixture *f, guint value)
{
    gboolean handled = FALSE;
    g_signal_emit_by_name(f->keys, "key-pressed", value, 0, 0, &handled);
    g_assert_true(handled);
}
static void lifecycle(void)
{
    Fixture f; init(&f, FALSE, 2);
    tio_composer_load(f.page, "\\x00\\x14", 0, 0, 5);
    g_signal_emit_by_name(f.send, "clicked");
    const guint8 expected[] = {0, 0x14, 0x14}; sent(&f, expected, sizeof expected);
    g_signal_emit_by_name(f.entry, "activate");
    g_assert_cmpuint(f.b.sends, ==, 1); g_assert_true(tio_composer_active(f.page));
    g_assert_cmpuint(f.b.histories, ==, 0);
    tio_composer_tx(f.page, 1); tio_composer_stop(f.page); g_assert_true(tio_composer_active(f.page));
    tio_composer_load(f.page, "MUST NOT REPLACE", 2, 0, 0);
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(f.entry)), ==, "\\x00\\x14");
    tio_composer_tx(f.page, 2); g_assert_false(tio_composer_active(f.page));
    g_assert_cmpuint(f.b.histories, ==, 1); g_assert_cmpstr(gtk_label_get_text(f.counts), ==, "#1");
    tio_composer_load(f.page, "wrong", 2, 3, 0); tio_composer_history_load(f.page, "\\x00\\x14");
    tio_composer_send(f.page); sent(&f, expected, sizeof expected);
    guint64 old = f.b.token;
    tio_composer_disconnected(f.page); tio_composer_complete(f.page, old, TRUE);
    g_assert_cmpuint(f.b.histories, ==, 1);
    tio_composer_send(f.page); guint64 current = f.b.token; g_assert_cmpuint(current, !=, old);
    tio_composer_complete(f.page, old, TRUE); g_assert_true(tio_composer_active(f.page));
    tio_composer_complete(f.page, current, FALSE); g_assert_false(tio_composer_active(f.page));
    f.b.ready = TIO_COMPOSER_BUSY; tio_composer_send(f.page); g_assert_false(tio_composer_active(f.page));
    f.b.ready = TIO_COMPOSER_READY; f.b.accept = FALSE; tio_composer_send(f.page);
    g_assert_false(tio_composer_active(f.page)); g_assert_cmpstr(f.b.status, ==, "Queue rejected");
    tio_composer_shutdown(f.page); guint probes = f.b.probes;
    tio_composer_complete(f.page, f.b.token, TRUE); tio_composer_refresh(f.page);
    gtk_editable_set_text(GTK_EDITABLE(f.entry), "shutdown");
    g_assert_cmpuint(f.b.probes, ==, probes); finish(&f);
}
static void notified(GObject *o, GParamSpec *p, gpointer data) { (void)o; (void)p; ++*(guint *)data; }
static void idle_and_preview(void)
{
    Fixture f; init(&f, FALSE, 2);
    GtkWidget *preview = GTK_WIDGET(f.preview);
    GtkWidget *scroll = gtk_widget_get_ancestor(preview, GTK_TYPE_SCROLLED_WINDOW);
    GtkWidget *popover = gtk_widget_get_ancestor(preview, GTK_TYPE_POPOVER);
    g_assert_nonnull(scroll); g_assert_nonnull(popover);
    g_assert_true(gtk_widget_is_ancestor(scroll, popover));
    g_assert_true(GTK_WIDGET(gtk_menu_button_get_popover(f.hex_options)) == popover);
    /* Preview belongs to the tucked-away HEX surface, not a permanent row. */
    g_assert_false(gtk_widget_get_visible(popover));
    g_assert_false(gtk_widget_get_mapped(preview));
    GtkPolicyType horizontal, vertical;
    gtk_scrolled_window_get_policy(GTK_SCROLLED_WINDOW(scroll), &horizontal, &vertical);
    g_assert_cmpint(horizontal, ==, GTK_POLICY_NEVER);
    g_assert_cmpint(vertical, ==, GTK_POLICY_AUTOMATIC);
    g_assert_cmpint(gtk_scrolled_window_get_max_content_height(GTK_SCROLLED_WINDOW(scroll)), >, 0);
    g_assert_true(gtk_scrolled_window_get_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll)));
    g_assert_true(gtk_label_get_wrap(f.preview));
    g_assert_false(gtk_label_get_single_line_mode(f.preview));
    g_assert_cmpint(gtk_label_get_ellipsize(f.preview), ==, PANGO_ELLIPSIZE_NONE);
    g_assert_true(gtk_label_get_selectable(f.preview));
    tio_composer_load(f.page, "A", 2, 0, 0);
    int small_min, small_natural, large_min, large_natural;
    gtk_widget_measure(f.page, GTK_ORIENTATION_VERTICAL, 320, &small_min, &small_natural, NULL, NULL);
    g_autofree char *large = g_strnfill(4096, 'A');
    tio_composer_load(f.page, large, 2, 0, 0);
    gtk_widget_measure(f.page, GTK_ORIENTATION_VERTICAL, 320, &large_min, &large_natural, NULL, NULL);
    g_assert_cmpint(large_min, ==, small_min);
    g_assert_cmpint(large_natural, ==, small_natural);
    g_assert_false(gtk_widget_get_visible(popover));
    const char *caption = gtk_label_get_text(f.preview);
    /* The payload summary stays bounded; GTK must expose all of that summary. */
    g_assert_cmpuint(strlen(caption), <, 100); g_assert_nonnull(strstr(caption, "4096"));
    gtk_label_select_region(f.preview, 0, -1);
    int selection_start, selection_end;
    g_assert_true(gtk_label_get_selection_bounds(f.preview, &selection_start, &selection_end));
    g_assert_cmpint(selection_start, ==, 0);
    g_assert_cmpint(selection_end, ==, g_utf8_strlen(caption, -1));
    gtk_label_select_region(f.preview, 0, 0);
    const char *tooltip = gtk_widget_get_tooltip_text(GTK_WIDGET(f.preview));
    g_assert_cmpuint(strlen(tooltip), <, 850); g_assert_nonnull(strstr(tooltip, "4096"));
    guint notifications = 0;
    g_signal_connect(f.preview, "notify::label", G_CALLBACK(notified), &notifications);
    g_signal_connect(f.preview, "notify::tooltip-text", G_CALLBACK(notified), &notifications);
    g_signal_connect(f.counts, "notify::label", G_CALLBACK(notified), &notifications);
    f.b.ready = TIO_COMPOSER_DISCONNECTED; tio_composer_refresh(f.page);
    guint probes = f.b.probes; spin(130); g_assert_cmpuint(f.b.probes, ==, probes);
    for (guint i = 0; i < 20; ++i) tio_composer_refresh(f.page);
    g_assert_cmpuint(notifications, ==, 0);
    tio_composer_load(f.page, "0G", 1, 0, 0);
    g_assert_cmpstr(gtk_label_get_text(f.preview), ==, "Invalid HEX");
    tio_composer_send(f.page); g_assert_cmpstr(f.b.status, ==, "Invalid HEX");
    g_assert_cmpuint(f.b.sends, ==, 0); finish(&f);
}
static void auto_schedule(void)
{
    Fixture f; init(&f, FALSE, 2);
    g_assert_cmpint(gtk_spin_button_get_value_as_int(f.interval), ==, 1000);
    gtk_spin_button_set_value(f.interval, 0); g_assert_cmpint(gtk_spin_button_get_value_as_int(f.interval), ==, 100);
    gtk_spin_button_set_value(f.interval, 9999999); g_assert_cmpint(gtk_spin_button_get_value_as_int(f.interval), ==, 3600000);
    gtk_spin_button_set_value(f.interval, 100); gtk_spin_button_set_value(f.limit, 2);
    tio_composer_load(f.page, "A", 2, 0, 0); g_signal_emit_by_name(f.auto_send, "clicked");
    g_assert_cmpuint(f.b.sends, ==, 1); guint probes = f.b.probes;
    spin(130); g_assert_cmpuint(f.b.sends, ==, 1); g_assert_cmpuint(f.b.probes, ==, probes);
    tio_composer_complete(f.page, f.b.token, TRUE);
    spin(45); g_assert_cmpuint(f.b.sends, ==, 1);
    spin(90); g_assert_cmpuint(f.b.sends, ==, 2);
    tio_composer_complete(f.page, f.b.token, TRUE);
    g_assert_false(tio_composer_active(f.page)); g_assert_cmpstr(gtk_label_get_text(f.counts), ==, "#2");
    probes = f.b.probes; spin(130); g_assert_cmpuint(f.b.probes, ==, probes);
    /* Zero count is unlimited. Stop midflight counts that write only on ack. */
    gtk_spin_button_set_value(f.limit, 0); g_signal_emit_by_name(f.auto_send, "clicked");
    g_assert_cmpstr(gtk_button_get_label(f.auto_send), ==, "Stop");
    tio_composer_stop(f.page); g_assert_true(tio_composer_active(f.page));
    g_assert_cmpstr(gtk_label_get_text(f.counts), ==, "#0");
    tio_composer_complete(f.page, f.b.token, TRUE); spin(130);
    g_assert_cmpuint(f.b.sends, ==, 3); g_assert_cmpstr(gtk_label_get_text(f.counts), ==, "#1");
    g_assert_false(tio_composer_active(f.page));
    gtk_spin_button_set_value(f.limit, 12); f.b.synchronous = TRUE;
    g_signal_emit_by_name(f.auto_send, "clicked");
    gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (tio_composer_active(f.page) && g_get_monotonic_time() < deadline) spin(2);
    g_assert_false(tio_composer_active(f.page));
    g_assert_cmpuint(f.b.sends, ==, 15); g_assert_cmpstr(gtk_label_get_text(f.counts), ==, "#12");
    finish(&f);
}
static void auto_busy_disconnect_destroy(void)
{
    Fixture f; init(&f, FALSE, 2);
    gtk_spin_button_set_value(f.interval, 100); tio_composer_load(f.page, "A", 2, 0, 0);
    g_signal_emit_by_name(f.auto_send, "clicked");
    f.b.ready = TIO_COMPOSER_BUSY; tio_composer_complete(f.page, f.b.token, TRUE);
    guint probes = f.b.probes; spin(130);
    g_assert_cmpuint(f.b.sends, ==, 1); g_assert_cmpuint(f.b.probes, ==, probes);
    f.b.ready = TIO_COMPOSER_READY; tio_composer_refresh(f.page); spin(15);
    g_assert_cmpuint(f.b.sends, ==, 2);
    tio_composer_complete(f.page, f.b.token, TRUE);
    f.b.ready = TIO_COMPOSER_DISCONNECTED; tio_composer_refresh(f.page);
    f.b.ready = TIO_COMPOSER_READY; tio_composer_refresh(f.page); spin(130);
    g_assert_cmpuint(f.b.sends, ==, 2); g_assert_false(tio_composer_active(f.page));
    /* Destroy with a scheduled timer and external child/controller references. */
    g_signal_emit_by_name(f.auto_send, "clicked"); tio_composer_complete(f.page, f.b.token, TRUE);
    g_object_ref(f.entry); guint sends = f.b.sends;
    g_object_unref(f.page); f.page = NULL;
    gtk_editable_set_text(GTK_EDITABLE(f.entry), "after destroy");
    g_signal_emit_by_name(f.entry, "activate"); spin(130);
    g_assert_cmpuint(f.b.sends, ==, sends);
    g_object_unref(f.entry); g_object_unref(f.keys); g_bytes_unref(f.b.sent); g_ptr_array_unref(f.b.items); g_free(f.b.status);
}
static void timed_presets(void)
{
    Fixture f; guint interval = 2500, count = 17;
    init_presets(&f, FALSE, 2, &interval, &count);
    g_assert_cmpint(gtk_spin_button_get_value_as_int(f.interval), ==, 2500);
    g_assert_cmpint(gtk_spin_button_get_value_as_int(f.limit), ==, 17);
    g_assert_false(tio_composer_active(f.page)); g_assert_cmpuint(f.b.sends, ==, 0);
    /* Persist text edits before focus-out; refresh must not replace the draft. */
    gtk_editable_set_text(GTK_EDITABLE(f.interval), "1500");
    gtk_editable_set_text(GTK_EDITABLE(f.limit), "42");
    g_assert_cmpuint(interval, ==, 1500); g_assert_cmpuint(count, ==, 42);
    tio_composer_refresh(f.page);
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(f.interval)), ==, "1500");
    const char *invalid[] = {"", "99", "3600001", "-100", "100x", "18446744073709551616"};
    for (guint i = 0; i < G_N_ELEMENTS(invalid); ++i) {
        gtk_editable_set_text(GTK_EDITABLE(f.interval), invalid[i]);
        g_assert_cmpuint(interval, ==, 1500);
    }
    gtk_editable_set_text(GTK_EDITABLE(f.limit), "1000001");
    g_assert_cmpuint(count, ==, 42);
    gtk_editable_set_text(GTK_EDITABLE(f.limit), "0"); g_assert_cmpuint(count, ==, 0);
    gtk_spin_button_set_value(f.interval, 3600000);
    gtk_spin_button_set_value(f.limit, 1000000);
    g_assert_cmpuint(interval, ==, 3600000); g_assert_cmpuint(count, ==, 1000000);
    /* Existing-tab profile loads replace the bound config in place. */
    interval = 100; count = 2; tio_composer_refresh(f.page);
    g_assert_cmpint(gtk_spin_button_get_value_as_int(f.interval), ==, 100);
    g_assert_cmpint(gtk_spin_button_get_value_as_int(f.limit), ==, 2);
    g_assert_cmpuint(interval, ==, 100); g_assert_cmpuint(count, ==, 2);
    g_assert_cmpuint(f.b.sends, ==, 0); g_assert_false(tio_composer_active(f.page));
    tio_composer_load(f.page, "private draft", 2, 0, 0);
    g_signal_emit_by_name(f.auto_send, "clicked");
    interval = 3600000; count = 0; tio_composer_refresh(f.page);
    g_assert_cmpint(gtk_spin_button_get_value_as_int(f.interval), ==, 3600000);
    g_assert_cmpint(gtk_spin_button_get_value_as_int(f.limit), ==, 0);
    tio_composer_complete(f.page, f.b.token, TRUE); spin(150);
    g_assert_cmpuint(f.b.sends, ==, 2);
    tio_composer_complete(f.page, f.b.token, TRUE);
    g_assert_false(tio_composer_active(f.page));
    g_assert_cmpuint(interval, ==, 3600000); g_assert_cmpuint(count, ==, 0);
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(f.entry)), ==, "private draft");
    /* Shutdown severs preset writes even when child widgets outlive the tab. */
    tio_composer_shutdown(f.page);
    gtk_spin_button_set_value(f.interval, 1000); gtk_spin_button_set_value(f.limit, 5);
    tio_composer_refresh(f.page);
    g_assert_cmpuint(interval, ==, 3600000); g_assert_cmpuint(count, ==, 0);
    finish(&f);
}
static void history_draft_and_clear(void)
{
    Fixture f; init(&f, FALSE, 2);
    tio_composer_load(f.page, "\\x00", 0, 0, 0); tio_composer_send(f.page); tio_composer_complete(f.page, f.b.token, TRUE);
    tio_composer_load(f.page, "C:\\users\\串口", 2, 3, 0);
    key(&f, GDK_KEY_Down); g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(f.entry)), ==, "C:\\users\\串口");
    key(&f, GDK_KEY_Up); tio_composer_send(f.page); const guint8 nul = 0; sent(&f, &nul, 1);
    tio_composer_complete(f.page, f.b.token, TRUE);
    /* Re-enter navigation because sending resets its cursor. */
    tio_composer_load(f.page, "C:\\users\\串口", 2, 3, 0); key(&f, GDK_KEY_Up); key(&f, GDK_KEY_Down);
    tio_composer_send(f.page); const char draft[] = "C:\\users\\串口\r\n"; sent(&f, draft, strlen(draft));
    tio_composer_complete(f.page, f.b.token, TRUE);
    tio_composer_load(f.page, "draft", 2, 0, 0); key(&f, GDK_KEY_Up);
    g_ptr_array_set_size(f.b.items, 0); key(&f, GDK_KEY_Down);
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(f.entry)), ==, "draft");
    gtk_editable_set_text(GTK_EDITABLE(f.entry), "edited"); key(&f, GDK_KEY_Down);
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(f.entry)), ==, "edited"); finish(&f);
}
static void legacy_hex_and_single_signals(void)
{
    Fixture f; init(&f, TRUE, 0);
    GtkCheckButton *hex = GTK_CHECK_BUTTON(g_object_ref_sink(gtk_check_button_new()));
    tio_composer_bind_hex(f.page, hex); gtk_check_button_set_active(hex, TRUE);
    gtk_editable_set_text(GTK_EDITABLE(f.entry), "00 14"); g_signal_emit_by_name(f.entry, "activate");
    const guint8 expected[] = {0, 0x14}; sent(&f, expected, 2);
    tio_composer_complete(f.page, f.b.token, TRUE); g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(f.entry)), ==, "");
    gtk_check_button_set_active(hex, FALSE);
    gtk_editable_set_text(GTK_EDITABLE(f.entry), "\\x00");
    f.b.synchronous = TRUE; g_signal_emit_by_name(f.send, "clicked"); sent(&f, expected, 1);
    g_assert_cmpuint(f.b.sends, ==, 2); g_assert_false(tio_composer_active(f.page));
    f.b.synchronous = FALSE; gtk_editable_set_text(GTK_EDITABLE(f.entry), "old"); tio_composer_send(f.page);
    gtk_editable_set_text(GTK_EDITABLE(f.entry), "new draft"); tio_composer_complete(f.page, f.b.token, TRUE);
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(f.entry)), ==, "new draft");
    tio_composer_load(f.page, "AB", 1, 0, 0); g_assert_true(gtk_check_button_get_active(hex));
    finish(&f); gtk_check_button_set_active(hex, FALSE); g_object_unref(hex);
}
static void null_fixture(void)
{
    tio_composer_attach(NULL, NULL, NULL, NULL, NULL, NULL);
    tio_composer_send(NULL); tio_composer_stop(NULL); tio_composer_refresh(NULL); tio_composer_disconnected(NULL);
    tio_composer_complete(NULL, 1, TRUE); tio_composer_tx(NULL, 1); tio_composer_shutdown(NULL);
    tio_composer_load(NULL, "A", 0, 0, 0); tio_composer_history_load(NULL, "A"); tio_composer_bind_hex(NULL, NULL);
    g_assert_false(tio_composer_active(NULL));
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL); if (!gtk_init_check()) return 77;
    g_test_add_func("/w6/composer-ui/lifecycle-history-interlock", lifecycle);
    g_test_add_func("/w6/composer-ui/idle-compact-preview-invalid-hex", idle_and_preview);
    g_test_add_func("/w6/composer-ui/auto-bounds-count-stop", auto_schedule);
    g_test_add_func("/w6/composer-ui/auto-busy-disconnect-destroy", auto_busy_disconnect_destroy);
    g_test_add_func("/w6/composer-ui/timed-presets-live-edit-restore", timed_presets);
    g_test_add_func("/w6/composer-ui/history-draft-clear", history_draft_and_clear);
    g_test_add_func("/w6/composer-ui/legacy-hex-single-signals", legacy_hex_and_single_signals);
    g_test_add_func("/w6/composer-ui/null-fixture", null_fixture);
    return g_test_run();
}
