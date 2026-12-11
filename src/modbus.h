/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gio/gio.h>
typedef struct {
    const char *endpoint; /* Active serial session Unix socket path */
    guint16 address, quantity, value;
    guint8 unit, function;
    /* 0: unknown (report response evidence only), 1: echo-free,
     * 2: adapter echoes each request before the device response. */
    guint echo_policy;
} TioModbusRequest;
GBytes *tio_modbus_frame(const TioModbusRequest *request, GError **error);
/* Full RTU response validation: CRC-16, unit/function, quantity and write echo. */
gchar *tio_modbus_decode(const TioModbusRequest *request, GBytes *response, GError **error);
void tio_modbus_request_async(const TioModbusRequest *request, GCancellable *cancel,
                             GAsyncReadyCallback callback, gpointer data);
gchar *tio_modbus_request_finish(GAsyncResult *result, GError **error);
