/* SPDX-License-Identifier: GPL-3.0-only */
/* Standalone: compile this file, not an additional copy of native_serial.c. */
#include "../src/native_serial.c"
static void queue_bound(void)
{
    TioNativeSerial s = {0};
    g_mutex_init(&s.mutex); s.events = g_async_queue_new();
    guint8 byte = 42;
    for (guint i=0; i<EVENT_LIMIT-2; ++i)
        g_assert_true(emit_bytes(&s,TIO_NATIVE_TX,&byte,1));
    g_assert_false(emit_bytes(&s,TIO_NATIVE_TX,&byte,1));
    status(&s,FALSE,"Disconnected");
    g_assert_true(s.stop);
    g_assert_cmpuint(s.event_count,==,EVENT_LIMIT-1);
    TioNativeEvent *event;
    while ((event=tio_native_poll(&s))) tio_native_event_free(event);
    g_assert_cmpuint(s.queued,==,0); g_assert_cmpuint(s.event_count,==,0);
    g_assert_cmpuint(s.rx_events,==,0);
    for (guint i=0; i<EVENT_LIMIT*2; ++i) status(&s,FALSE,"Waiting");
    g_assert_cmpuint(s.event_count,==,EVENT_LIMIT-1);
    while ((event=tio_native_poll(&s))) tio_native_event_free(event);
    g_async_queue_unref(s.events); g_mutex_clear(&s.mutex);
}
static void init_queue(TioNativeSerial *s)
{
    g_mutex_init(&s->mutex); s->events = g_async_queue_new(); s->commands = g_async_queue_new();
    s->connected = TRUE;
}
static void clear_queue(TioNativeSerial *s)
{
    TioNativeEvent *e;
    while ((e = tio_native_poll(s))) tio_native_event_free(e);
    discard_commands(s);
    g_assert_cmpuint(s->rx_events, ==, 0); g_assert_cmpuint(s->event_count, ==, 0);
    g_assert_cmpuint(s->queued, ==, 0);
    g_async_queue_unref(s->events); g_async_queue_unref(s->commands); g_mutex_clear(&s->mutex);
}
static void reject_exclusive(TioNativeSerial *s, GBytes *bytes)
{
    g_autoptr(GError) error = NULL;
    g_assert_false(tio_native_send_ready(s));
    g_assert_false(tio_native_send_exclusive(s, bytes, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_BUSY);
    if (s) g_assert_cmpint(g_async_queue_length(s->commands), ==, 0);
}
static void rx_only_backlog(void)
{
    TioNativeSerial s = {0}; init_queue(&s);
    const guint8 rx[] = {0, 42, 255};
    g_autoptr(GBytes) bytes = g_bytes_new_static("new", 3);
    for (guint i = 0; i < 128; ++i) g_assert_true(emit_bytes(&s, TIO_NATIVE_RX, rx, sizeof rx));
    g_assert_true(tio_native_pending(&s)); g_assert_true(tio_native_send_ready(&s));
    g_assert_true(tio_native_send_exclusive(&s, bytes, NULL));
    g_assert_false(tio_native_send_ready(&s));
    g_assert_cmpuint(s.sending, ==, 3);
    g_assert_cmpuint(s.event_count, ==, 128); g_assert_cmpuint(s.rx_events, ==, 128);
    g_assert_cmpuint(s.queued, ==, 128 * sizeof rx);
    Command *c = g_async_queue_try_pop(s.commands);
    g_assert_nonnull(c); g_assert_true(g_bytes_equal(c->bytes, bytes)); command_free(c);
    for (guint i = 0; i < 128; ++i) {
        TioNativeEvent *e = tio_native_poll(&s);
        g_assert_nonnull(e); g_assert_cmpint(e->kind, ==, TIO_NATIVE_RX);
        gsize size; const void *data = g_bytes_get_data(e->bytes, &size);
        g_assert_cmpmem(data, size, rx, sizeof rx); tio_native_event_free(e);
    }
    clear_queue(&s);
}
static void tx_status_barriers(void)
{
    TioNativeSerial s = {0}; init_queue(&s);
    g_autoptr(GBytes) bytes = g_bytes_new_static("new", 3);
    guint8 byte = 42;
    /* Worker still writing, then finished with its confirmation pending. */
    s.sending = 3; reject_exclusive(&s, bytes);
    g_assert_true(emit_bytes(&s, TIO_NATIVE_TX, &byte, 1));
    s.sending = 0;
    g_assert_true(emit_bytes(&s, TIO_NATIVE_RX, &byte, 1));
    g_assert_true(tio_native_idle(&s)); reject_exclusive(&s, bytes);
    g_assert_cmpuint(s.rx_events, ==, 1); g_assert_cmpuint(s.event_count, ==, 2);
    tio_native_event_free(tio_native_poll(&s));
    g_assert_true(tio_native_send_ready(&s));
    /* Probe succeeded, but a reconnect happens before the atomic enqueue.
     * The new device must not receive this old UI submission. */
    status(&s, FALSE, "Disconnected"); status(&s, TRUE, "Connected");
    reject_exclusive(&s, bytes);
    TioNativeEvent *e = tio_native_poll(&s);
    g_assert_cmpint(e->kind, ==, TIO_NATIVE_RX); tio_native_event_free(e);
    g_assert_cmpuint(s.rx_events, ==, 0); reject_exclusive(&s, bytes);
    tio_native_event_free(tio_native_poll(&s)); reject_exclusive(&s, bytes);
    tio_native_event_free(tio_native_poll(&s));
    g_assert_true(tio_native_send_ready(&s));
    s.stop = TRUE; reject_exclusive(&s, bytes);
    s.stop = FALSE; s.connected = FALSE; reject_exclusive(&s, bytes);
    reject_exclusive(NULL, bytes);
    clear_queue(&s);
}
static void normal_send_unchanged(void)
{
    TioNativeSerial s = {0}; init_queue(&s);
    g_autoptr(GBytes) bytes = g_bytes_new_static("new", 3);
    g_autoptr(GBytes) empty = g_bytes_new_static("", 0);
    status(&s, TRUE, "Connected");
    g_assert_true(tio_native_send(&s, bytes, NULL));
    g_assert_true(tio_native_send(&s, bytes, NULL));
    g_assert_cmpuint(s.sending, ==, 6); g_assert_cmpint(g_async_queue_length(s.commands), ==, 2);
    s.sending = SEND_LIMIT;
    g_autoptr(GError) error = NULL;
    g_assert_false(tio_native_send(&s, bytes, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_FAILED);
    g_assert_true(tio_native_send(NULL, empty, NULL));
    clear_queue(&s);
}
int main(int argc,char **argv)
{
    g_test_init(&argc,&argv,NULL);
    g_test_add_func("/native/event-count-budget",queue_bound);
    g_test_add_func("/native/rx-only-backlog",rx_only_backlog);
    g_test_add_func("/native/tx-status-barriers",tx_status_barriers);
    g_test_add_func("/native/normal-send-unchanged",normal_send_unchanged);
    return g_test_run();
}
