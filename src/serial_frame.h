/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>
typedef enum { TIO_FRAME_RX, TIO_FRAME_TX } TioFrameDirection;
typedef enum { TIO_DISPLAY_TEXT, TIO_DISPLAY_HEX, TIO_DISPLAY_DUAL } TioDisplayMode;
typedef struct {
    TioFrameDirection direction;
    gint64 arrival_us, delta_us;
    guint64 sequence;
    gboolean first_row;
    guint8 data[16];
    gsize length;
} TioSerialFrame;
typedef struct {
    GQueue frames;
    gsize bytes, limit;
    guint64 total[2], buffered_lines, evicted_lines, rows, text_lines;
    gboolean paused, have_arrival, line_open[2], last_cr[2];
    gint64 last_arrival_us, sampled_us;
    guint64 sampled[2];
    double rate[2];
} TioSerialFrames;
void tio_serial_frames_init(TioSerialFrames *frames, gsize limit, gint64 monotonic_us);
/* Drop retained rows and display line/pause state. Session byte totals and
 * throughput rates, sample totals and sample time remain intact. */
void tio_serial_frames_clear(TioSerialFrames *frames);
void tio_serial_frames_pause(TioSerialFrames *frames, gboolean pause);
/* Arrival is monotonic backend arrival time, shared by RX and TX. Intake stores
 * bounded raw rows only; normal text mode never formats binary display strings. */
void tio_serial_frames_feed(TioSerialFrames *frames, TioFrameDirection direction,
                           const guint8 *bytes, gsize length, gint64 arrival_us);
/* Caller owns result. Continuations reserve the same timestamp column but do
 * not repeat the frame's stamp. HEX omits the ASCII sidebar. */
gchar *tio_serial_frame_format(const TioSerialFrame *frame, guint mode, gboolean timestamps);
void tio_serial_frames_sample(TioSerialFrames *frames, gint64 monotonic_us);
double tio_serial_frame_bits(const char *bits, const char *parity, const char *stops);
/* Compatibility helper for old callers; the display never shows utilization. */
double tio_serial_frames_utilization(const TioSerialFrames *frames, TioFrameDirection direction,
                                    guint baud, double frame_bits);
