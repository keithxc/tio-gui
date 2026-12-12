/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>

typedef struct _TioNativeSerial TioNativeSerial;
typedef struct {
    const char *device;
    guint baud, bits, stops;
    guint parity; /* none, odd, even */
    guint flow;   /* none, RTS/CTS, XON/XOFF */
    gboolean reconnect;
    guint dtr_default, rts_default; /* unchanged, low, high */
    guint output_delay, output_line_delay; /* milliseconds */
    guint auto_connect; /* direct, new device, newest device */
    const char *exclude_devices; /* optional path regular expression */
    const char *device_id; /* optional stable macOS USB identity */
} TioNativeConfig;
typedef enum { TIO_NATIVE_STATUS, TIO_NATIVE_RX, TIO_NATIVE_TX, TIO_NATIVE_DONE } TioNativeEventKind;
typedef struct {
    TioNativeEventKind kind;
    gint64 arrival_us; /* Monotonic transport timestamp before UI dispatch. */
    GBytes *bytes;
    gchar *message;
    gboolean connected;
    gboolean line_control; /* STATUS from a driver-acknowledged line operation. */
    gchar *device;
} TioNativeEvent;

/* All public calls belong to the UI thread. Only the worker touches the port.
 * Events and sends are bounded; bytes are never replayed after reconnect. */
GStrv tio_native_devices(void);
TioNativeSerial *tio_native_start(const TioNativeConfig *config, GError **error);
gboolean tio_native_send(TioNativeSerial *serial, GBytes *bytes, GError **error);
/* Connected, not stopping/writing, and no queued events except RX. Does not
 * consume events. Exclusive send rechecks this barrier atomically on enqueue. */
gboolean tio_native_send_ready(TioNativeSerial *serial);
gboolean tio_native_send_exclusive(TioNativeSerial *serial, GBytes *bytes, GError **error);
/* line 0: DTR, 1: RTS, 2: 250 ms Break (high ignored). */
gboolean tio_native_line(TioNativeSerial *serial, guint line, gboolean high, GError **error);
TioNativeEvent *tio_native_poll(TioNativeSerial *serial);
/* Finish the worker, then drain queued events before destroying the session. */
void tio_native_finish(TioNativeSerial *serial);
gboolean tio_native_pending(TioNativeSerial *serial);
void tio_native_event_free(TioNativeEvent *event);
void tio_native_stop(TioNativeSerial *serial);

/* Worker queue drained; safe to advance a sequence. */
gboolean tio_native_idle(TioNativeSerial *serial);
gboolean tio_native_pulse(TioNativeSerial *serial, guint line, guint milliseconds, GError **error);

/* NULL for devices without a stable USB serial identity. Caller owns string. */
gchar *tio_native_device_identity(const char *device);
