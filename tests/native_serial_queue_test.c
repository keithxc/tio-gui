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
    for (guint i=0; i<EVENT_LIMIT*2; ++i) status(&s,FALSE,"Waiting");
    g_assert_cmpuint(s.event_count,==,EVENT_LIMIT-1);
    while ((event=tio_native_poll(&s))) tio_native_event_free(event);
    g_async_queue_unref(s.events); g_mutex_clear(&s.mutex);
}
int main(int argc,char **argv)
{
    g_test_init(&argc,&argv,NULL); g_test_add_func("/native/event-count-budget",queue_bound); return g_test_run();
}
