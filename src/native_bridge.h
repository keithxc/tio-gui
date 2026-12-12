/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "native_serial.h"
#include <gio/gio.h>
typedef struct _TioNativeBridge TioNativeBridge;
TioNativeBridge *tio_native_bridge_new(TioNativeSerial *serial, GError **error);
const char *tio_native_bridge_path(TioNativeBridge *bridge);
gboolean tio_native_bridge_receive(TioNativeBridge *bridge, const guint8 *bytes, gsize length, GError **error);
gboolean tio_native_bridge_tick(TioNativeBridge *bridge, GError **error);
void tio_native_bridge_free(TioNativeBridge *bridge);

gboolean tio_native_bridge_drained(TioNativeBridge *bridge);
void tio_native_bridge_reusable(TioNativeBridge *bridge);
/* One-shot transfer ownership: a closed RX destination may precede the task's
 * result. Keep draining TX while active; FALSE acknowledges that result and
 * retires serial RX, including queued/late bytes. Never use for Modbus. */
void tio_native_bridge_transfer_state(TioNativeBridge *bridge, gboolean active);
/* tick still reports the original RX closure. An owned transfer must await its
 * task result before deciding whether that closure was terminal. TX failures
 * are never deferred. drained remains FALSE while the RX error is pending. */
gboolean tio_native_bridge_waiting_for_transfer(TioNativeBridge *bridge);
