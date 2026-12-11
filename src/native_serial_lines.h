/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "native_serial.h"
/* Bit positions: DTR, RTS, CTS, DSR, DCD, RI. Unknown is never shown as Low.
 * POSIX reads modem bits; Windows manual outputs are configured/driver-acked,
 * never a measurement of the physical electrical level. */
enum { TIO_LINE_DTR=1, TIO_LINE_RTS=2, TIO_LINE_CTS=4,
       TIO_LINE_DSR=8, TIO_LINE_DCD=16, TIO_LINE_RI=32 };
typedef struct { guint supported, high; gboolean connected; guint acknowledged; } TioNativeLines;
/* UI thread: reads a locked worker snapshot; never opens a port. */
TioNativeLines tio_native_lines(TioNativeSerial *serial);
