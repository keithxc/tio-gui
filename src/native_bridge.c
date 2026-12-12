/* SPDX-License-Identifier: GPL-3.0-only */
#include "native_bridge.h"
#include <glib/gstdio.h>
#include <gio/gunixsocketaddress.h>
#include "transport_socket.h"
struct _TioNativeBridge {
    TioNativeSerial *serial;
    GSocketService *service;
    GSocketConnection *connection;
    GByteArray *received;
    gchar *directory, *path;
    gboolean eof, write_closed, reusable, transfer_owned, rx_finished;
    GError *failure, *rx_failure;
};
static gboolean incoming(GSocketService *service, GSocketConnection *connection, GObject *source, gpointer data)
{
    (void)service; (void)source; TioNativeBridge *bridge = data;
    if (bridge->connection && bridge->reusable) {
        /* The client's close and this accept can precede the next UI tick.
         * Observe EOF and drain existing work before considering a new owner. */
        g_autoptr(GError) error = NULL;
        if (!tio_native_bridge_tick(bridge, &error)) {
            if (!bridge->failure) bridge->failure = error ? g_steal_pointer(&error)
                : g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "Transfer bridge failed");
            return FALSE;
        }
        if (bridge->eof && !bridge->received->len && tio_native_idle(bridge->serial)) {
            GSocket *old = g_socket_connection_get_socket(bridge->connection);
            /* On macOS HUP also means SHUT_WR: that client still owns its reply
             * stream. A zero-byte send probes the write side without placing
             * protocol bytes on the stream. Only a failed write side permits
             * retirement; a half-close must keep waiting for its serial reply. */
            gssize result = g_socket_send(old, "", 0, NULL, &error);
            if (result < 0 && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)) {
                g_io_stream_close(G_IO_STREAM(bridge->connection), NULL, NULL);
                g_clear_object(&bridge->connection);
                bridge->eof = bridge->write_closed = FALSE;
            }
        }
    }
    if (bridge->connection) return FALSE;
    bridge->connection = g_object_ref(connection);
    g_socket_set_blocking(g_socket_connection_get_socket(connection), FALSE); return TRUE;
}
TioNativeBridge *tio_native_bridge_new(TioNativeSerial *serial, GError **error)
{
    TioNativeBridge *bridge = g_new0(TioNativeBridge, 1); bridge->serial = serial;
    bridge->received = g_byte_array_new();
    bridge->directory = g_dir_make_tmp("tio-transfer-XXXXXX", error);
    g_autoptr(GSocketAddress) address = NULL;
    if (!bridge->directory) goto failed;
    bridge->path = g_build_filename(bridge->directory, "stream", NULL);
    if (!tio_transport_socket_path_valid(bridge->path)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Transfer socket path is too long"); goto failed;
    }
    bridge->service = g_socket_service_new();
    address = g_unix_socket_address_new(bridge->path);
    if (!g_socket_listener_add_address(G_SOCKET_LISTENER(bridge->service), address, G_SOCKET_TYPE_STREAM,
        G_SOCKET_PROTOCOL_DEFAULT, NULL, NULL, error)) goto failed;
    g_signal_connect(bridge->service, "incoming", G_CALLBACK(incoming), bridge);
    return bridge;
failed:
    tio_native_bridge_free(bridge); return NULL;
}
const char *tio_native_bridge_path(TioNativeBridge *bridge) { return bridge->path; }
gboolean tio_native_bridge_receive(TioNativeBridge *bridge, const guint8 *bytes, gsize length, GError **error)
{
    if (bridge->failure) { g_propagate_error(error, g_error_copy(bridge->failure)); return FALSE; }
    if (bridge->rx_finished || (bridge->transfer_owned && bridge->rx_failure)) return TRUE;
    if (bridge->rx_failure) { g_propagate_error(error, g_error_copy(bridge->rx_failure)); return FALSE; }
    if (length > 8 * 1024 * 1024 - bridge->received->len) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, "Transfer receive queue overflow"); return FALSE;
    }
    g_byte_array_append(bridge->received, bytes, (guint)length); return TRUE;
}
gboolean tio_native_bridge_tick(TioNativeBridge *bridge, GError **error)
{
    if (bridge->failure) { g_propagate_error(error, g_error_copy(bridge->failure)); return FALSE; }
    if (!bridge->connection) return TRUE;
    GSocket *socket = g_socket_connection_get_socket(bridge->connection);
    if (bridge->received->len && !bridge->write_closed) {
        g_autoptr(GError) local = NULL;
        gssize count = g_socket_send(socket, (const char *)bridge->received->data, bridge->received->len, NULL, &local);
        if (count > 0) g_byte_array_remove_range(bridge->received, 0, (guint)count);
        else if (local && !g_error_matches(local, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)) {
            bridge->write_closed = TRUE;
            if (g_error_matches(local, G_IO_ERROR, G_IO_ERROR_BROKEN_PIPE) ||
                g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED) ||
                g_error_matches(local, G_IO_ERROR, G_IO_ERROR_CLOSED))
                bridge->rx_failure = g_steal_pointer(&local);
            else {
                bridge->failure = g_steal_pointer(&local);
                g_propagate_error(error, g_error_copy(bridge->failure)); return FALSE;
            }
        }
    }
    if (!bridge->eof && tio_native_idle(bridge->serial)) {
        char buffer[16384]; g_autoptr(GError) local = NULL;
        gssize count = g_socket_receive(socket, buffer, sizeof buffer, NULL, &local);
        if (count == 0) bridge->eof = TRUE;
        if (count > 0) {
            g_autoptr(GBytes) bytes = g_bytes_new(buffer, (gsize)count);
            if (!tio_native_send(bridge->serial, bytes, &local)) {
                bridge->failure = local ? g_steal_pointer(&local)
                    : g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "Transfer serial delivery failed");
                g_propagate_error(error, g_error_copy(bridge->failure)); return FALSE;
            }
        } else if (local && !g_error_matches(local, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)) {
            if (bridge->transfer_owned && !bridge->reusable &&
                g_error_matches(local, G_IO_ERROR, G_IO_ERROR_CONNECTION_CLOSED)) {
                /* Closing with unread RX can reset a one-shot worker's socket
                 * after its final TX. Keep queued RX and its first error until
                 * the task result acknowledges closure; never retry writes. */
                bridge->eof = bridge->write_closed = TRUE;
                if (!bridge->rx_finished && !bridge->rx_failure)
                    bridge->rx_failure = g_steal_pointer(&local);
            } else {
                bridge->failure = g_steal_pointer(&local);
                g_propagate_error(error, g_error_copy(bridge->failure)); return FALSE;
            }
        }
    }
    /* A worker can close before its GTask callback. Only its owner can retire
     * failed RX after receiving the result; socket EOF/HUP is not that result.
     * Ordinary clients still get the original closed reply-stream error. */
    if (bridge->rx_failure) {
        g_propagate_error(error, g_error_copy(bridge->rx_failure)); return FALSE;
    }
    return TRUE;
}
void tio_native_bridge_free(TioNativeBridge *bridge)
{
    if (!bridge) return;
    if (bridge->service) { g_socket_service_stop(bridge->service); g_signal_handlers_disconnect_by_data(bridge->service, bridge); g_socket_listener_close(G_SOCKET_LISTENER(bridge->service)); }
    if (bridge->connection) g_io_stream_close(G_IO_STREAM(bridge->connection), NULL, NULL);
    g_clear_object(&bridge->connection); g_clear_object(&bridge->service); g_byte_array_unref(bridge->received);
    if (bridge->path) g_unlink(bridge->path);
    if (bridge->directory) g_rmdir(bridge->directory);
    g_clear_error(&bridge->failure);
    g_clear_error(&bridge->rx_failure);
    g_free(bridge->directory); g_free(bridge->path); g_free(bridge);
}

gboolean tio_native_bridge_drained(TioNativeBridge *bridge) { return !bridge->failure && !bridge->rx_failure && bridge->eof && !bridge->received->len && tio_native_idle(bridge->serial); }

void tio_native_bridge_reusable(TioNativeBridge *bridge) { bridge->reusable = TRUE; }

void tio_native_bridge_transfer_state(TioNativeBridge *bridge, gboolean active)
{
    g_return_if_fail(!bridge->reusable);
    bridge->transfer_owned = TRUE;
    if (!active) {
        bridge->rx_finished = bridge->write_closed = TRUE;
        g_byte_array_set_size(bridge->received, 0);
        g_clear_error(&bridge->rx_failure);
    }
}

gboolean tio_native_bridge_waiting_for_transfer(TioNativeBridge *bridge)
{
    return bridge->transfer_owned && bridge->rx_failure && !bridge->failure;
}
