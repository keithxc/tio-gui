/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "native_serial_lines.h"
#include <gio/gio.h>
#ifdef G_OS_WIN32
#include <windows.h>
#endif
typedef struct { GBytes *bytes; guint line; gboolean high; guint pulse_ms; gint64 pulse_due; } Command;
struct _TioNativeSerial {
    TioNativeConfig config;
    gchar *device, *device_id;
    GRegex *exclude;
    GStrv initial_devices;
    GThread *thread;
    GAsyncQueue *events, *commands;
    GMutex mutex;
    gboolean stop, connected;
    gsize queued, sending;
    guint event_count, rx_events;
    TioNativeLines lines;
#ifdef G_OS_WIN32
    GHashTable *arrivals;
    guint scan;
#endif
#ifdef G_OS_WIN32
    HANDLE port;
#else
    int port;
    gboolean exclusive;
#endif
};
void tio_native_lines_refresh(TioNativeSerial *s);
gboolean tio_native_lines_set(TioNativeSerial *s, guint line, gboolean high);
/* Worker pulse: toggle a freshly verified state and remember its restoration. */
gboolean tio_native_lines_pulse_start(TioNativeSerial *s, guint line, gboolean *restore);
