/* SPDX-License-Identifier: GPL-3.0-only */
#include "modbus.h"
#include <string.h>
#include <glib/gstdio.h>
static void codec(void)
{
    TioModbusRequest request = {.unit=1,.function=3,.quantity=10};
    g_autoptr(GBytes) frame = tio_modbus_frame(&request, NULL);
    const guint8 expected[] = {1,3,0,0,0,10,0xc5,0xcd};
    gsize length; const guint8 *bytes = g_bytes_get_data(frame, &length);
    g_assert_cmpmem(bytes, length, expected, sizeof expected);
    request.quantity=2;
    guint8 response[] = {1,3,4,0x12,0x34,0xab,0xcd,0x00,0x20};
    g_autoptr(GBytes) reply = g_bytes_new(response, sizeof response);
    g_autofree gchar *text = tio_modbus_decode(&request, reply, NULL);
    g_assert_nonnull(text); g_assert_nonnull(strstr(text, "4660")); g_assert_nonnull(strstr(text, "43981"));
    response[8] ^= 0xff; g_autoptr(GBytes) wrong = g_bytes_new(response, sizeof response);
    g_assert_null(tio_modbus_decode(&request, wrong, NULL));
    guint8 exception[] = {1,0x83,2,0xc0,0xf1};
    g_autoptr(GBytes) ex = g_bytes_new(exception, sizeof exception); g_autoptr(GError) error = NULL;
    g_assert_null(tio_modbus_decode(&request, ex, &error)); g_assert_nonnull(strstr(error->message, "exception 0x02"));
    request.address=65535; request.quantity=2; g_assert_null(tio_modbus_frame(&request, NULL));
    request.unit=248; request.address=0; request.quantity=1; g_assert_null(tio_modbus_frame(&request, NULL));
    request.unit=1; request.function=5; request.value=2; g_assert_null(tio_modbus_frame(&request, NULL));
    request.value=1; g_autoptr(GBytes) write = tio_modbus_frame(&request, NULL);
    g_autofree gchar *ack = tio_modbus_decode(&request, write, NULL); g_assert_nonnull(strstr(ack, "write unconfirmed"));
    request.echo_policy=1;
    g_autofree gchar *confirmed=tio_modbus_decode(&request,write,NULL);
    g_assert_nonnull(strstr(confirmed,"acknowledged"));
    request.echo_policy=2;
    g_autofree gchar *echo_free=tio_modbus_decode(&request,write,NULL);
    g_assert_nonnull(strstr(echo_free,"acknowledged"));
    request.echo_policy=3; g_assert_null(tio_modbus_frame(&request,NULL));
}
typedef struct { gboolean done; gchar *text; GError *error; } Result;
static void completed(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; Result *sink = data; sink->text=tio_modbus_request_finish(result,&sink->error);sink->done=TRUE;
}
static void roundtrip(void)
{
    const char *endpoint=g_getenv("TIO_TEST_MODBUS_ENDPOINT");
    if (!endpoint) {g_test_skip("Run modbus_acceptance.py");return;}
    TioModbusRequest request={.unit=1,.function=3,.quantity=2,.endpoint=endpoint};
    Result result={0};tio_modbus_request_async(&request,NULL,completed,&result);
    while(!result.done)g_main_context_iteration(NULL,TRUE);
    if (g_getenv("TIO_TEST_EXPECT_ERROR")) { g_assert_nonnull(result.error); g_assert_null(result.text); g_clear_error(&result.error); return; }
    if(result.error)g_test_message("%s",result.error->message);
    g_assert_no_error(result.error);g_assert_nonnull(strstr(result.text,"4660"));g_assert_nonnull(strstr(result.text,"43981"));g_free(result.text);
}
typedef struct { GSocketListener *listener; guint copies; } Peer;
static gpointer write_peer(gpointer data)
{
    Peer *peer=data; g_autoptr(GError) error=NULL;
    g_autoptr(GSocketConnection) connection=g_socket_listener_accept(peer->listener,NULL,NULL,&error);
    g_assert_no_error(error); g_assert_nonnull(connection);
    g_socket_set_timeout(g_socket_connection_get_socket(connection),2);
    guint8 frame[8]; gsize length=0;
    g_assert_true(g_input_stream_read_all(g_io_stream_get_input_stream(G_IO_STREAM(connection)),frame,8,&length,NULL,&error));
    g_assert_no_error(error); g_assert_cmpuint(length,==,8);
    for (guint i=0;i<peer->copies;i++)
        g_assert_true(g_output_stream_write_all(g_io_stream_get_output_stream(G_IO_STREAM(connection)),frame,8,NULL,NULL,&error));
    g_assert_no_error(error); return NULL;
}
static void write_policies(void)
{
    g_autofree gchar *dir=g_dir_make_tmp("mb-XXXXXX",NULL);
    g_autofree gchar *path=g_build_filename(dir,"s",NULL);
    for (guint policy=0;policy<=2;policy++) {
        g_autoptr(GSocketListener) listener=g_socket_listener_new();
        g_autoptr(GSocketAddress) address=g_unix_socket_address_new(path);
        g_assert_true(g_socket_listener_add_address(listener,address,G_SOCKET_TYPE_STREAM,G_SOCKET_PROTOCOL_DEFAULT,NULL,NULL,NULL));
        Peer peer={listener,policy==2?2:1}; GThread *thread=g_thread_new("modbus-peer",write_peer,&peer);
        TioModbusRequest request={.unit=1,.function=6,.address=7,.value=42,.endpoint=path,.echo_policy=policy};
        Result result={0}; tio_modbus_request_async(&request,NULL,completed,&result);
        gint64 deadline=g_get_monotonic_time()+5*G_TIME_SPAN_SECOND;
        while (!result.done && g_get_monotonic_time()<deadline) {
            while(g_main_context_iteration(NULL,FALSE)) {} g_usleep(1000);
        }
        g_assert_true(result.done); g_assert_no_error(result.error); g_assert_nonnull(result.text);
        g_assert_nonnull(strstr(result.text,policy?"acknowledged":"write unconfirmed"));
        g_free(result.text); g_thread_join(thread); g_socket_listener_close(listener); g_unlink(path);
    }
    g_rmdir(dir);
}
int main(int argc,char **argv)
{
    g_test_init(&argc,&argv,NULL);g_test_add_func("/modbus/codec-validation",codec);g_test_add_func("/modbus/roundtrip",roundtrip);g_test_add_func("/modbus/write-transport-policies",write_policies);return g_test_run();
}
