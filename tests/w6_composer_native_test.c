/* SPDX-License-Identifier: GPL-3.0-only */
/* Isolate the real GTK adapter against a deterministic worker/event queue.
 * Names are private to this executable, so it can also link native-console
 * without replacing any production symbols used by other modules. */
#define tio_native_composer_setup test_composer_setup
#define tio_native_send_ready test_worker_ready
#define tio_native_send_exclusive test_worker_send_exclusive
#define tio_transfer_active test_transfer_active
#define tio_sequence_runner_active test_sequence_active
#define tio_settings_push_history test_history_push
#define tio_capture_record test_capture_record
#define tio_log_model_command test_log_command
#define native_translate test_translate
#define tio_native_console_set_status test_status
#include "../src/native_composer.c"

struct _TioNativeSerial {
    gboolean idle;
    GQueue events;
    GBytes *accepted;
    guint sends;
    gboolean reconnect_on_submit;
};
gboolean test_worker_ready(TioNativeSerial *serial)
{
    if (!serial || !serial->idle) return FALSE;
    for (GList *p = serial->events.head; p; p = p->next)
        if (((TioNativeEvent *)p->data)->kind != TIO_NATIVE_RX) return FALSE;
    return TRUE;
}
gboolean test_worker_send_exclusive(TioNativeSerial *serial, GBytes *bytes, GError **error)
{
    if (serial->reconnect_on_submit) {
        serial->reconnect_on_submit = FALSE;
        TioNativeEvent *e = g_new0(TioNativeEvent, 1); e->kind = TIO_NATIVE_STATUS;
        g_queue_push_tail(&serial->events, e);
    }
    if (!test_worker_ready(serial)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, "Serial data channel is not ready"); return FALSE;
    }
    ++serial->sends; serial->idle = FALSE;
    g_clear_pointer(&serial->accepted, g_bytes_unref); serial->accepted = g_bytes_ref(bytes); return TRUE;
}
gboolean test_transfer_active(const TioTransfer *transfer) { return transfer != NULL; }
gboolean test_sequence_active(const TioSequenceRunner *runner) { return runner != NULL; }
void test_history_push(TioSettings *settings, const char *text)
{ g_ptr_array_add(settings->history, g_strdup(text)); }
gboolean test_capture_record(TioCapture *capture, TioCaptureKind kind, const guint8 *bytes, gsize length, gint64 time)
{ (void)capture; (void)kind; (void)bytes; (void)length; (void)time; return TRUE; }
void test_log_command(TioLogModel *model, const char *text, gint64 time)
{ (void)model; (void)text; (void)time; }
const char *test_translate(const char *id) { return id; }
void test_status(Tab *tab, const char *text) { (void)tab; (void)text; }
static void dispatch(Tab *tab)
{
    TioNativeEvent *event;
    while ((event = g_queue_pop_head(&tab->serial->events))) {
        if (event->kind == TIO_NATIVE_TX) tio_composer_tx(tab->page, g_bytes_get_size(event->bytes));
        g_clear_pointer(&event->bytes, g_bytes_unref); g_free(event);
    }
    tio_composer_refresh(tab->page);
}
static void enqueue(TioNativeSerial *serial, TioNativeEventKind kind, const void *bytes, gsize length)
{
    TioNativeEvent *e = g_new0(TioNativeEvent, 1); e->kind = kind;
    if (kind == TIO_NATIVE_RX || kind == TIO_NATIVE_TX) e->bytes = g_bytes_new(bytes, length);
    g_queue_push_tail(&serial->events, e);
}
static void auto_controls(GtkWidget *root, GtkButton **button, GtkSpinButton **interval, GtkSpinButton **limit)
{
    if (GTK_IS_BUTTON(root) && !g_strcmp0(gtk_button_get_label(GTK_BUTTON(root)), "Auto")) *button = GTK_BUTTON(root);
    if (GTK_IS_SPIN_BUTTON(root)) {
        GtkSpinButton *spin = GTK_SPIN_BUTTON(root);
        if (gtk_adjustment_get_lower(gtk_spin_button_get_adjustment(spin)) == 100) *interval = spin;
        else *limit = spin;
    }
    for (GtkWidget *w = gtk_widget_get_first_child(root); w; w = gtk_widget_get_next_sibling(w))
        auto_controls(w, button, interval, limit);
}
static void queued_tx_barrier(void)
{
    App app = {0}; app.settings.history = g_ptr_array_new_with_free_func(g_free);
    TioNativeSerial worker = {.idle=TRUE};
    Tab tab = {.app=&app, .connected=TRUE, .serial=&worker};
    tab.page = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0)); tab.workspace.root = tab.page;
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0); gtk_box_append(GTK_BOX(tab.page), row);
    tab.send = GTK_ENTRY(gtk_entry_new()); gtk_box_append(GTK_BOX(row), GTK_WIDGET(tab.send));
    const char *endings[] = {"None", "LF", "CR", "CRLF", NULL};
    tab.ending = GTK_DROP_DOWN(gtk_drop_down_new_from_strings(endings)); gtk_box_append(GTK_BOX(row), GTK_WIDGET(tab.ending));
    tab.send_button = GTK_BUTTON(gtk_button_new()); gtk_box_append(GTK_BOX(row), GTK_WIDGET(tab.send_button));
    tab.hex_tx = GTK_CHECK_BUTTON(g_object_ref_sink(gtk_check_button_new()));
    test_composer_setup(&tab);
    gtk_editable_set_text(GTK_EDITABLE(tab.send), "new");
    /* Exactly the failure window: write finished, old confirmation not read.
     * Even identical bytes/length must not acknowledge a newly accepted send. */
    enqueue(&worker, TIO_NATIVE_TX, "new", 3);
    tio_composer_refresh(tab.page); tio_composer_send(tab.page);
    g_assert_cmpuint(worker.sends, ==, 0); g_assert_false(tio_composer_active(tab.page));
    dispatch(&tab); g_assert_cmpuint(app.settings.history->len, ==, 0);
    worker.idle = FALSE;
    tio_composer_send(tab.page); g_assert_cmpuint(worker.sends, ==, 0);
    worker.idle = TRUE;
    enqueue(&worker, TIO_NATIVE_STATUS, NULL, 0);
    tio_composer_send(tab.page); g_assert_cmpuint(worker.sends, ==, 0);
    g_assert_cmpuint(worker.events.length, ==, 1); dispatch(&tab);
    /* A transition between the UI probe and submission is rejected by the
     * exclusive worker API, without accepting bytes for the new device. */
    worker.reconnect_on_submit = TRUE;
    g_autoptr(GBytes) raced = g_bytes_new_static("old device", 10);
    g_autoptr(GError) error = NULL;
    g_assert_false(send(raced, 0, &tab, &error)); g_assert_error(error, G_IO_ERROR, G_IO_ERROR_BUSY);
    g_assert_cmpuint(worker.sends, ==, 0); dispatch(&tab);
    tab.quick_send_timer = 1; tio_composer_send(tab.page); tab.quick_send_timer = 0;
    tab.sequence_runner = (TioSequenceRunner *)&worker; tio_composer_send(tab.page); tab.sequence_runner = NULL;
    tab.transfer = (TioTransfer *)&worker; tio_composer_send(tab.page); tab.transfer = NULL;
    tab.bridge = (TioNativeBridge *)&worker; tio_composer_send(tab.page); tab.bridge = NULL;
    g_assert_cmpuint(worker.sends, ==, 0);
    /* Constant incoming data must neither starve Auto nor be drained by the
     * readiness probe or send callback. It cannot acknowledge this send. */
    for (guint i = 0; i < 64; ++i) enqueue(&worker, TIO_NATIVE_RX, "new", 3);
    gtk_check_button_set_active(tab.hex_tx, TRUE); gtk_editable_set_text(GTK_EDITABLE(tab.send), "00 14");
    g_signal_emit_by_name(tab.send, "activate");
    g_assert_cmpuint(worker.sends, ==, 1); g_assert_true(tio_composer_active(tab.page));
    g_assert_cmpuint(worker.events.length, ==, 64);
    const guint8 expected[] = {0, 0x14}; gsize length;
    const void *bytes = g_bytes_get_data(worker.accepted, &length);
    g_assert_cmpmem(bytes, length, expected, sizeof expected);
    g_assert_cmpuint(app.settings.history->len, ==, 0);
    dispatch(&tab); g_assert_true(tio_composer_active(tab.page));
    g_assert_cmpuint(app.settings.history->len, ==, 0);
    worker.idle = TRUE;
    enqueue(&worker, TIO_NATIVE_TX, expected, 1); dispatch(&tab);
    g_assert_true(tio_composer_active(tab.page));
    enqueue(&worker, TIO_NATIVE_TX, expected + 1, 1); dispatch(&tab);
    g_assert_false(tio_composer_active(tab.page)); g_assert_cmpuint(app.settings.history->len, ==, 1);
    g_assert_cmpstr(g_ptr_array_index(app.settings.history, 0), ==, "00 14");
    /* Exercise the actual Auto timer through this adapter with RX waiting at
     * both the initial and scheduled submissions. No worker timing is involved. */
    GtkButton *auto_send = NULL; GtkSpinButton *interval = NULL, *limit = NULL;
    auto_controls(tab.page, &auto_send, &interval, &limit);
    g_assert_nonnull(auto_send); g_assert_nonnull(interval); g_assert_nonnull(limit);
    gtk_spin_button_set_value(interval, 100); gtk_spin_button_set_value(limit, 2);
    enqueue(&worker, TIO_NATIVE_RX, "rx", 2);
    g_signal_emit_by_name(auto_send, "clicked");
    g_assert_cmpuint(worker.sends, ==, 2); g_assert_cmpuint(worker.events.length, ==, 1);
    worker.idle = TRUE; enqueue(&worker, TIO_NATIVE_TX, expected, sizeof expected); dispatch(&tab);
    for (guint i = 0; i < 64; ++i) enqueue(&worker, TIO_NATIVE_RX, "rx", 2);
    gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
    while (worker.sends < 3 && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE); g_usleep(1000);
    }
    g_assert_cmpuint(worker.sends, ==, 3); g_assert_cmpuint(worker.events.length, ==, 64);
    worker.idle = TRUE; enqueue(&worker, TIO_NATIVE_TX, expected, sizeof expected); dispatch(&tab);
    g_assert_false(tio_composer_active(tab.page)); g_assert_cmpuint(app.settings.history->len, ==, 3);
    tio_composer_shutdown(tab.page); g_object_unref(tab.page); g_object_unref(tab.hex_tx);
    g_bytes_unref(worker.accepted); g_ptr_array_unref(app.settings.history);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL); if (!gtk_init_check()) return 77;
    g_test_add_func("/w6/composer-native/queued-tx-barrier-exclusive-hex", queued_tx_barrier);
    return g_test_run();
}
