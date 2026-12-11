/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_frame.h"
#include <math.h>
#include <string.h>
/* Charge each raw row for its storage and worst-case rendered row. This bounds
 * both the model and text view under the existing display retention budget. */
#define ROW_COST (sizeof(TioSerialFrame) + 128)
void tio_serial_frames_init(TioSerialFrames *f, gsize limit, gint64 now)
{
    memset(f, 0, sizeof *f); g_queue_init(&f->frames);
    f->limit = limit; f->sampled_us = now;
}
void tio_serial_frames_clear(TioSerialFrames *f)
{
    g_queue_clear_full(&f->frames, g_free); f->bytes = 0;
    f->rows = f->text_lines = f->buffered_lines = f->evicted_lines = 0;
    f->paused = f->have_arrival = FALSE;
    memset(f->line_open, 0, sizeof f->line_open);
    memset(f->last_cr, 0, sizeof f->last_cr);
}
void tio_serial_frames_pause(TioSerialFrames *f, gboolean pause)
{
    if (f->paused == pause) return;
    f->paused = pause; f->buffered_lines = f->evicted_lines = 0;
}
static void count_text(TioSerialFrames *f, guint dir, const guint8 *bytes, gsize length)
{
    for (gsize i = 0; i < length; ++i) {
        guint8 b = bytes[i];
        if (b == '\n' && f->last_cr[dir]) { f->last_cr[dir] = FALSE; continue; }
        if (!f->line_open[dir]) { ++f->text_lines; f->line_open[dir] = TRUE; }
        if (b == '\r' || b == '\n') f->line_open[dir] = FALSE;
        f->last_cr[dir] = b == '\r';
    }
}
void tio_serial_frames_feed(TioSerialFrames *f, TioFrameDirection dir,
                           const guint8 *bytes, gsize length, gint64 arrival)
{
    g_return_if_fail(dir == TIO_FRAME_RX || dir == TIO_FRAME_TX);
    g_return_if_fail(bytes || !length);
    if (!length) return;
    gint64 delta = f->have_arrival ? MAX((gint64)0, arrival - f->last_arrival_us) : 0;
    f->last_arrival_us = f->have_arrival ? MAX(f->last_arrival_us, arrival) : arrival;
    f->have_arrival = TRUE; f->total[dir] += length;
    count_text(f, dir, bytes, length);
    for (gsize offset = 0; offset < length;) {
        gsize count = MIN((gsize)16, length - offset);
        ++f->rows;
        if (f->paused) ++f->buffered_lines;
        if (ROW_COST <= f->limit) {
            while (f->bytes > f->limit - ROW_COST) {
                g_free(g_queue_pop_head(&f->frames)); f->bytes -= ROW_COST;
                if (f->paused) ++f->evicted_lines;
            }
            TioSerialFrame *row = g_new0(TioSerialFrame, 1);
            row->arrival_us = arrival; row->delta_us = delta; row->direction = dir;
            row->first_row = offset == 0; row->length = count; row->sequence = f->rows;
            memcpy(row->data, bytes + offset, count);
            g_queue_push_tail(&f->frames, row); f->bytes += ROW_COST;
        } else if (f->paused) ++f->evicted_lines;
        offset += count;
    }
}
gchar *tio_serial_frame_format(const TioSerialFrame *row, guint mode, gboolean timestamps)
{
    if (mode != TIO_DISPLAY_HEX && mode != TIO_DISPLAY_DUAL) return g_strdup("");
    GString *line = g_string_sized_new(112);
    if (timestamps) {
        g_autofree gchar *stamp = g_strdup_printf("[+%" G_GINT64_FORMAT " ms]", row->delta_us / 1000);
        g_string_append_printf(line, "%*s ", 22, row->first_row ? stamp : "");
    }
    g_string_append(line, row->direction == TIO_FRAME_RX ? "RX  " : "TX  ");
    for (gsize i = 0; i < 16; ++i) {
        if (i < row->length) g_string_append_printf(line, "%02X ", row->data[i]);
        else g_string_append(line, "   ");
    }
    if (mode == TIO_DISPLAY_DUAL) {
        g_string_append(line, " | ");
        for (gsize i = 0; i < 16; ++i) {
            guint8 b = i < row->length ? row->data[i] : ' ';
            g_string_append_c(line, b >= 32 && b <= 126 ? (char)b : '.');
        }
        g_string_append_c(line, '|');
    }
    g_string_append_c(line, '\n'); return g_string_free(line, FALSE);
}
void tio_serial_frames_sample(TioSerialFrames *f, gint64 now)
{
    if (now <= f->sampled_us) return;
    double seconds = (now - f->sampled_us) / 1000000.0;
    double alpha = -expm1(-seconds / 1.5);
    for (guint i = 0; i < 2; ++i) {
        double instant = (f->total[i] - f->sampled[i]) / seconds;
        f->rate[i] += alpha * (instant - f->rate[i]);
        if (f->rate[i] < 0.5) f->rate[i] = 0;
        f->sampled[i] = f->total[i];
    }
    f->sampled_us = now;
}
double tio_serial_frame_bits(const char *bits, const char *parity, const char *stops)
{
    double data = bits ? g_ascii_strtod(bits, NULL) : 8;
    double stop = stops ? g_ascii_strtod(stops, NULL) : 1;
    if (data < 5 || data > 8) data = 8;
    if (stop != 1 && stop != 1.5 && stop != 2) stop = 1;
    return 1 + data + stop + (parity && strcmp(parity, "none") != 0 ? 1 : 0);
}
double tio_serial_frames_utilization(const TioSerialFrames *f, TioFrameDirection d, guint baud, double bits)
{
    return baud && bits > 0 ? f->rate[d] * bits * 100.0 / baud : 0;
}
