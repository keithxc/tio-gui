/* SPDX-License-Identifier: GPL-3.0-only */
/* Standalone bridge unit test with a deterministic serial sink. */
#include "../src/native_bridge.c"
static GByteArray *sent;
static gboolean serial_idle = TRUE;
static gboolean serial_fail;
gboolean tio_native_idle(TioNativeSerial *s) { (void)s; return serial_idle; }
gboolean tio_native_send(TioNativeSerial *s, GBytes *bytes, GError **error)
{
    (void)s; gsize size; const guint8 *data=g_bytes_get_data(bytes,&size);
    if (serial_fail) { g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"serial delivery failed"); return FALSE; }
    g_assert_cmpuint(size,<=,G_MAXUINT);
    g_byte_array_append(sent,data,(guint)size); return TRUE;
}
static void pump(TioNativeBridge *bridge)
{
    for (guint i=0;i<10;i++) {
        while (g_main_context_iteration(NULL,FALSE)) {}
        g_autoptr(GError) error = NULL;
        if (!tio_native_bridge_tick(bridge,&error)) {
            g_assert_nonnull(error); g_assert_true(tio_native_bridge_waiting_for_transfer(bridge));
        } else g_assert_no_error(error);
        g_usleep(1000);
    }
}
static GSocketConnection *open_client(TioNativeBridge *bridge)
{
    g_autoptr(GSocketClient) client=g_socket_client_new();
    g_autoptr(GSocketAddress) address=g_unix_socket_address_new(tio_native_bridge_path(bridge));
    GSocketConnection *connection=g_socket_client_connect(client,G_SOCKET_CONNECTABLE(address),NULL,NULL);
    g_assert_nonnull(connection); return connection;
}
static GSocketConnection *connect_client(TioNativeBridge *bridge)
{
    GSocketConnection *connection = open_client(bridge);
    pump(bridge); return connection;
}
static void half_close_reply(void)
{
    sent=g_byte_array_new();
    TioNativeBridge *bridge=tio_native_bridge_new((TioNativeSerial *)1,NULL); g_assert_nonnull(bridge);
    tio_native_bridge_reusable(bridge);
    GSocketConnection *connection=connect_client(bridge);
    GSocket *socket=g_socket_connection_get_socket(connection);
    g_assert_cmpint(g_socket_send(socket,"request",7,NULL,NULL),==,7);
    g_assert_true(g_socket_shutdown(socket,FALSE,TRUE,NULL)); pump(bridge);
    g_assert_cmpmem(sent->data,sent->len,"request",7);
    /* HUP alone also describes this half-close on Darwin. A new client must
     * not steal the response while the original client can still read it. */
    GSocketConnection *competitor = open_client(bridge);
    GSocket *other = g_socket_connection_get_socket(competitor);
    g_socket_send(other,"wrong",5,NULL,NULL); pump(bridge);
    g_assert_cmpmem(sent->data,sent->len,"request",7);
    g_io_stream_close(G_IO_STREAM(competitor),NULL,NULL); g_object_unref(competitor);
    g_assert_true(tio_native_bridge_receive(bridge,(const guint8 *)"reply",5,NULL)); pump(bridge);
    char bytes[5]; g_socket_set_timeout(socket,1);
    g_assert_cmpint(g_socket_receive(socket,bytes,sizeof bytes,NULL,NULL),==,5);
    g_assert_cmpmem(bytes,5,"reply",5);
    g_io_stream_close(G_IO_STREAM(connection),NULL,NULL); g_object_unref(connection); pump(bridge);
    connection=connect_client(bridge); socket=g_socket_connection_get_socket(connection);
    g_assert_cmpint(g_socket_send(socket,"next",4,NULL,NULL),==,4); pump(bridge);
    g_assert_cmpmem(sent->data,sent->len,"requestnext",11);
    g_io_stream_close(G_IO_STREAM(connection),NULL,NULL); g_object_unref(connection);
    /* The next accept runs before any tick has observed the previous close. */
    for (guint i = 0; i < 20; i++) {
        connection = open_client(bridge); socket = g_socket_connection_get_socket(connection);
        g_assert_cmpint(g_socket_send(socket,"x",1,NULL,NULL),==,1); pump(bridge);
        g_assert_cmpuint(sent->len,==,12+i);
        g_io_stream_close(G_IO_STREAM(connection),NULL,NULL); g_object_unref(connection);
    }
    tio_native_bridge_free(bridge); g_byte_array_unref(sent);
}
static void busy_serial_keeps_owner(void)
{
    sent = g_byte_array_new(); serial_idle = TRUE;
    TioNativeBridge *bridge = tio_native_bridge_new((TioNativeSerial *)1,NULL); g_assert_nonnull(bridge);
    tio_native_bridge_reusable(bridge);
    GSocketConnection *connection = connect_client(bridge);
    g_io_stream_close(G_IO_STREAM(connection),NULL,NULL); g_object_unref(connection);
    serial_idle = FALSE;
    GSocketConnection *competitor = open_client(bridge);
    g_socket_send(g_socket_connection_get_socket(competitor),"wrong",5,NULL,NULL); pump(bridge);
    g_assert_cmpuint(sent->len,==,0);
    g_io_stream_close(G_IO_STREAM(competitor),NULL,NULL); g_object_unref(competitor);
    serial_idle = TRUE;
    connection = open_client(bridge);
    g_assert_cmpint(g_socket_send(g_socket_connection_get_socket(connection),"next",4,NULL,NULL),==,4); pump(bridge);
    g_assert_cmpmem(sent->data,sent->len,"next",4);
    g_io_stream_close(G_IO_STREAM(connection),NULL,NULL); g_object_unref(connection);
    tio_native_bridge_free(bridge); g_byte_array_unref(sent);
}
static void failed_send_is_terminal(void)
{
    sent=g_byte_array_new();
    TioNativeBridge *bridge=tio_native_bridge_new((TioNativeSerial *)1,NULL); g_assert_nonnull(bridge);
    g_autoptr(GSocketConnection) connection=connect_client(bridge);
    g_io_stream_close(G_IO_STREAM(connection),NULL,NULL);
    g_assert_true(tio_native_bridge_receive(bridge,(const guint8 *)"reply",5,NULL));
    g_autoptr(GError) error=NULL; gboolean ok=TRUE;
    gint64 deadline=g_get_monotonic_time()+G_TIME_SPAN_SECOND;
    while (ok && g_get_monotonic_time()<deadline) { ok=tio_native_bridge_tick(bridge,&error); g_usleep(1000); }
    g_assert_false(ok); g_assert_nonnull(error); g_clear_error(&error);
    g_assert_cmpuint(bridge->received->len,==,5);
    g_assert_false(tio_native_bridge_receive(bridge,(const guint8 *)"later",5,&error));
    g_assert_nonnull(error);
    tio_native_bridge_free(bridge); g_byte_array_unref(sent);
}
static void transfer_close_before_result(void)
{
    sent = g_byte_array_new(); serial_idle = TRUE;
    TioNativeBridge *bridge = tio_native_bridge_new((TioNativeSerial *)1,NULL);
    g_assert_nonnull(bridge); tio_native_bridge_transfer_state(bridge,TRUE);
    g_autoptr(GSocketConnection) connection = connect_client(bridge);
    const guint8 abort[] = {24,24};
    g_assert_cmpint(g_socket_send(g_socket_connection_get_socket(connection),(const char *)abort,2,NULL,NULL),==,2);
    g_io_stream_close(G_IO_STREAM(connection),NULL,NULL);
    /* Force RX failure before serial TX can drain, with task completion still
     * pending. Neither EOF-first nor callback-first ordering is required. */
    serial_idle = FALSE;
    g_assert_true(tio_native_bridge_receive(bridge,(const guint8 *)"late",4,NULL)); pump(bridge);
    g_assert_nonnull(bridge->rx_failure); g_assert_false(bridge->eof);
    g_autoptr(GError) error = NULL;
    g_assert_false(tio_native_bridge_tick(bridge,&error));
    g_assert_nonnull(error); g_assert_true(tio_native_bridge_waiting_for_transfer(bridge));
    g_assert_false(tio_native_bridge_drained(bridge)); g_assert_cmpuint(sent->len,==,0);
    serial_idle = TRUE; pump(bridge);
    g_assert_cmpmem(sent->data,sent->len,abort,2); g_assert_true(bridge->eof);
    /* EOF also precedes final status, and RX can arrive after EOF. */
    g_assert_true(tio_native_bridge_receive(bridge,(const guint8 *)"later",5,NULL)); pump(bridge);
    g_assert_false(tio_native_bridge_drained(bridge));
    tio_native_bridge_transfer_state(bridge,FALSE); pump(bridge);
    g_assert_true(tio_native_bridge_drained(bridge));
    g_assert_true(tio_native_bridge_receive(bridge,(const guint8 *)"after result",12,NULL)); pump(bridge);
    g_assert_true(tio_native_bridge_drained(bridge)); g_assert_cmpmem(sent->data,sent->len,abort,2);
    tio_native_bridge_free(bridge); g_byte_array_unref(sent);
}
static void transfer_result_before_drain(void)
{
    sent = g_byte_array_new(); serial_idle = TRUE;
    TioNativeBridge *bridge = tio_native_bridge_new((TioNativeSerial *)1,NULL);
    g_assert_nonnull(bridge); tio_native_bridge_transfer_state(bridge,TRUE);
    g_autoptr(GSocketConnection) connection = connect_client(bridge);
    const guint8 abort[] = {24,24};
    GSocket *socket = g_socket_connection_get_socket(connection);
    g_assert_cmpint(g_socket_send(socket,(const char *)abort,2,NULL,NULL),==,2);
    g_assert_true(g_socket_shutdown(socket,FALSE,TRUE,NULL));
    serial_idle = FALSE;
    g_assert_true(tio_native_bridge_receive(bridge,(const guint8 *)"late",4,NULL));
    tio_native_bridge_transfer_state(bridge,FALSE); pump(bridge);
    g_assert_false(tio_native_bridge_drained(bridge)); g_assert_cmpuint(sent->len,==,0);
    serial_idle = TRUE; pump(bridge);
    g_assert_true(tio_native_bridge_drained(bridge)); g_assert_cmpmem(sent->data,sent->len,abort,2);
    tio_native_bridge_free(bridge); g_byte_array_unref(sent);
}
static void transfer_close_with_unread_rx(gconstpointer data)
{
    gboolean result_first = GPOINTER_TO_INT(data) == 0;
    gboolean queued_rx = GPOINTER_TO_INT(data) == 2;
    sent = g_byte_array_new(); serial_idle = TRUE;
    TioNativeBridge *bridge = tio_native_bridge_new((TioNativeSerial *)1,NULL);
    g_assert_nonnull(bridge); tio_native_bridge_transfer_state(bridge,TRUE);
    g_autoptr(GSocketConnection) connection = open_client(bridge);
    while (!bridge->connection) g_main_context_iteration(NULL,TRUE);
    GSocket *client = g_socket_connection_get_socket(connection);
    GSocket *socket = g_socket_connection_get_socket(bridge->connection);
    g_autoptr(GError) error = NULL;
    /* Put RX in the worker's real receive queue and leave it unread. Closing
     * this client produces a read reset on Linux, or lawful EOF on Darwin. */
    g_assert_true(tio_native_bridge_receive(bridge,(const guint8 *)"unread",6,&error));
    g_assert_true(tio_native_bridge_tick(bridge,&error)); g_assert_no_error(error);
    g_assert_cmpuint(bridge->received->len,==,0);
    g_assert_true(g_socket_condition_wait(client,G_IO_IN,NULL,&error)); g_assert_no_error(error);
    g_assert_true((g_socket_condition_check(client,G_IO_IN) & G_IO_IN) != 0);
    const guint8 abort[] = {24,24};
    g_assert_cmpint(g_socket_send(client,(const char *)abort,2,NULL,&error),==,2);
    g_assert_no_error(error);
    g_assert_true(g_io_stream_close(G_IO_STREAM(connection),NULL,&error)); g_assert_no_error(error);
    if (result_first) tio_native_bridge_transfer_state(bridge,FALSE);
    g_assert_false(tio_native_bridge_drained(bridge));
    g_assert_true(g_socket_condition_wait(socket,G_IO_IN,NULL,&error)); g_assert_no_error(error);
    g_assert_true(tio_native_bridge_tick(bridge,&error)); g_assert_no_error(error);
    g_assert_cmpmem(sent->data,sent->len,abort,2);
    GError *first_rx_failure = NULL;
    if (queued_rx) {
        /* Observe a failed reply write separately, before reading closure.
         * Its pending bytes and original error belong to the task callback. */
        g_assert_true(tio_native_bridge_receive(bridge,(const guint8 *)"pending",7,&error));
        serial_idle = FALSE;
        g_assert_false(tio_native_bridge_tick(bridge,&error)); g_assert_nonnull(error);
        g_clear_error(&error); first_rx_failure = bridge->rx_failure;
        g_assert_nonnull(first_rx_failure); g_assert_false(bridge->eof);
        serial_idle = TRUE;
    }
    g_assert_true(g_socket_condition_wait(socket,G_IO_IN,NULL,&error)); g_assert_no_error(error);
    gboolean ok = tio_native_bridge_tick(bridge,&error);
    g_assert_null(bridge->failure); g_assert_true(bridge->eof);
    if (bridge->rx_failure) {
        g_assert_false(ok); g_assert_nonnull(error);
        g_assert_true(bridge->write_closed);
    } else {
        /* Orderly read EOF alone need not close the reply stream. */
        g_assert_true(ok); g_assert_no_error(error);
    }
    g_clear_error(&error);
    if (first_rx_failure) g_assert_true(bridge->rx_failure == first_rx_failure);
    if (!result_first) {
        if (!bridge->rx_failure) {
            /* On EOF platforms, establish reply closure with a real write. */
            g_assert_true(tio_native_bridge_receive(bridge,(const guint8 *)"pending",7,&error));
            g_assert_false(tio_native_bridge_tick(bridge,&error)); g_assert_nonnull(error);
            g_clear_error(&error); queued_rx = TRUE;
        }
        g_assert_true(tio_native_bridge_waiting_for_transfer(bridge));
        g_assert_false(tio_native_bridge_drained(bridge));
        g_assert_cmpuint(bridge->received->len,==,queued_rx ? 7 : 0);
        first_rx_failure = bridge->rx_failure;
        g_assert_true(tio_native_bridge_receive(bridge,(const guint8 *)"later",5,&error));
        g_assert_false(tio_native_bridge_tick(bridge,&error)); g_assert_nonnull(error);
        g_clear_error(&error);
        g_assert_true(bridge->rx_failure == first_rx_failure);
        g_assert_cmpuint(bridge->received->len,==,queued_rx ? 7 : 0);
        tio_native_bridge_transfer_state(bridge,FALSE);
    }
    g_assert_true(tio_native_bridge_tick(bridge,&error)); g_assert_no_error(error);
    g_assert_true(tio_native_bridge_drained(bridge));
    g_assert_true(tio_native_bridge_receive(bridge,(const guint8 *)"after result",12,&error));
    g_assert_true(tio_native_bridge_tick(bridge,&error)); g_assert_no_error(error);
    g_assert_true(tio_native_bridge_drained(bridge));
    g_assert_cmpmem(sent->data,sent->len,abort,2);
    tio_native_bridge_free(bridge); g_byte_array_unref(sent);
}
static void transfer_serial_failure(void)
{
    sent = g_byte_array_new(); serial_idle = TRUE;
    TioNativeBridge *bridge = tio_native_bridge_new((TioNativeSerial *)1,NULL);
    g_assert_nonnull(bridge); tio_native_bridge_transfer_state(bridge,TRUE);
    g_autoptr(GSocketConnection) connection = connect_client(bridge);
    g_assert_cmpint(g_socket_send(g_socket_connection_get_socket(connection),"tx",2,NULL,NULL),==,2);
    g_io_stream_close(G_IO_STREAM(connection),NULL,NULL);
    g_assert_true(tio_native_bridge_receive(bridge,(const guint8 *)"late",4,NULL));
    serial_fail = TRUE;
    g_autoptr(GError) error = NULL;
    g_assert_false(tio_native_bridge_tick(bridge,&error));
    g_assert_error(error,G_IO_ERROR,G_IO_ERROR_FAILED); g_clear_error(&error);
    g_assert_false(tio_native_bridge_waiting_for_transfer(bridge));
    tio_native_bridge_transfer_state(bridge,FALSE);
    g_assert_false(tio_native_bridge_tick(bridge,&error));
    g_assert_error(error,G_IO_ERROR,G_IO_ERROR_FAILED);
    g_assert_false(tio_native_bridge_drained(bridge)); g_assert_cmpuint(sent->len,==,0);
    serial_fail = FALSE; tio_native_bridge_free(bridge); g_byte_array_unref(sent);
}
int main(int argc,char **argv)
{
    g_test_init(&argc,&argv,NULL);
    g_test_add_func("/bridge/half-close-reply-and-reuse",half_close_reply);
    g_test_add_func("/bridge/busy-serial-keeps-owner",busy_serial_keeps_owner);
    g_test_add_func("/bridge/send-failure-terminal",failed_send_is_terminal);
    g_test_add_func("/bridge/transfer-close-before-result",transfer_close_before_result);
    g_test_add_func("/bridge/transfer-result-before-drain",transfer_result_before_drain);
    g_test_add_data_func("/bridge/unread-rx-result-before-tick",GINT_TO_POINTER(0),transfer_close_with_unread_rx);
    g_test_add_data_func("/bridge/unread-rx-tick-before-result",GINT_TO_POINTER(1),transfer_close_with_unread_rx);
    g_test_add_data_func("/bridge/unread-rx-queued-before-result",GINT_TO_POINTER(2),transfer_close_with_unread_rx);
    g_test_add_func("/bridge/transfer-serial-failure",transfer_serial_failure);
    return g_test_run();
}
