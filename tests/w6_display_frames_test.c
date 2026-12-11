/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_frame.h"
#include <math.h>
#include <string.h>
static TioSerialFrame *tail(TioSerialFrames *f) { return g_queue_peek_tail(&f->frames); }
static void modes_binary_and_stamps(void)
{
    TioSerialFrames f; tio_serial_frames_init(&f, 4096, 0);
    const guint8 bytes[] = {0, 0x1b, '\n', 'A', 0x7e, 0x7f, 0x80, 0xff};
    tio_serial_frames_feed(&f, TIO_FRAME_RX, bytes, sizeof bytes, 4000);
    TioSerialFrame *row = tail(&f);
    g_assert_cmpint(row->delta_us, ==, 0);
    g_assert_cmpuint(row->length, ==, sizeof bytes);
    g_assert_cmpmem(row->data, row->length, bytes, sizeof bytes);
    g_autofree gchar *text = tio_serial_frame_format(row, TIO_DISPLAY_TEXT, TRUE);
    g_assert_cmpstr(text, ==, "");
    g_autofree gchar *hex = tio_serial_frame_format(row, TIO_DISPLAY_HEX, FALSE);
    g_assert_true(g_str_has_prefix(hex, "RX  00 1B 0A 41 7E 7F 80 FF"));
    g_assert_null(strchr(hex, '|')); g_assert_null(strchr(hex, '['));
    g_autofree gchar *dual = tio_serial_frame_format(row, TIO_DISPLAY_DUAL, TRUE);
    g_assert_nonnull(strstr(dual, "[+0 ms]"));
    g_assert_nonnull(strstr(dual, " | ...A~...        |\n"));
    g_assert_null(strchr(dual, '\033'));
    /* RX and TX use one arrival clock. Empty reads never reset it. */
    tio_serial_frames_feed(&f, TIO_FRAME_RX, NULL, 0, 7000);
    tio_serial_frames_feed(&f, TIO_FRAME_TX, bytes, sizeof bytes, 19000);
    g_assert_cmpint(tail(&f)->delta_us, ==, 15000);
    tio_serial_frames_feed(&f, TIO_FRAME_RX, bytes, sizeof bytes, 27000);
    g_assert_cmpint(tail(&f)->delta_us, ==, 8000);
    tio_serial_frames_feed(&f, TIO_FRAME_RX, bytes, sizeof bytes, 26000);
    g_assert_cmpint(tail(&f)->delta_us, ==, 0);
    tio_serial_frames_clear(&f);
}
static void split_and_alignment(void)
{
    TioSerialFrames f; tio_serial_frames_init(&f, 4096, 0);
    guint8 bytes[35]; for (guint i = 0; i < sizeof bytes; ++i) bytes[i] = 32 + i;
    tio_serial_frames_feed(&f, TIO_FRAME_RX, bytes, sizeof bytes, 1234000);
    g_assert_cmpuint(g_queue_get_length(&f.frames), ==, 3);
    for (GList *item = f.frames.head; item; item = item->next) {
        TioSerialFrame *row = item->data;
        g_assert_cmpint(row->arrival_us, ==, 1234000);
        g_assert_cmpint(row->delta_us, ==, 0);
        g_autofree gchar *on = tio_serial_frame_format(row, TIO_DISPLAY_DUAL, TRUE);
        g_autofree gchar *off = tio_serial_frame_format(row, TIO_DISPLAY_DUAL, FALSE);
        g_assert_cmpint(strchr(on, '|') - on, ==, 76);
        g_assert_cmpint(strchr(off, '|') - off, ==, 53);
        if (item == f.frames.head) g_assert_nonnull(strstr(on, "[+0 ms]"));
        else g_assert_null(strchr(on, '['));
        g_assert_cmpuint(strlen(on), ==, 96);
    }
    tio_serial_frames_clear(&f);
}
static void frozen_retention(void)
{
    TioSerialFrames f; tio_serial_frames_init(&f, 1024, 0);
    tio_serial_frames_feed(&f, TIO_FRAME_RX, (const guint8 *)"before", 6, 1234000);
    tio_serial_frames_pause(&f, TRUE);
    guint8 bytes[4096]; memset(bytes, 0xff, sizeof bytes);
    tio_serial_frames_feed(&f, TIO_FRAME_TX, bytes, sizeof bytes, 9876000);
    g_assert_true(f.paused); g_assert_cmpuint(f.buffered_lines, ==, 256);
    g_assert_cmpuint(f.evicted_lines, >, 0); g_assert_cmpuint(f.bytes, <=, f.limit);
    g_assert_cmpuint(f.total[0], ==, 6); g_assert_cmpuint(f.total[1], ==, 4096);
    tio_serial_frames_pause(&f, FALSE);
    g_assert_cmpuint(f.buffered_lines, ==, 0); g_assert_false(f.paused);
    tio_serial_frames_clear(&f);
    tio_serial_frames_init(&f, 1, 0);
    tio_serial_frames_feed(&f, TIO_FRAME_RX, bytes, sizeof bytes, 0);
    g_assert_cmpuint(f.bytes, ==, 0); g_assert_cmpuint(f.total[0], ==, sizeof bytes);
    tio_serial_frames_clear(&f);
}
static void text_line_counts(void)
{
    TioSerialFrames f; tio_serial_frames_init(&f, 1024, 0);
    tio_serial_frames_feed(&f, TIO_FRAME_RX, (const guint8 *)"abc", 3, 0);
    g_assert_cmpuint(f.text_lines, ==, 1);
    tio_serial_frames_feed(&f, TIO_FRAME_RX, (const guint8 *)"def\r", 4, 1);
    tio_serial_frames_feed(&f, TIO_FRAME_RX, (const guint8 *)"\nnext\n", 6, 2);
    g_assert_cmpuint(f.text_lines, ==, 2);
    tio_serial_frames_feed(&f, TIO_FRAME_TX, (const guint8 *)"tx\n", 3, 3);
    g_assert_cmpuint(f.text_lines, ==, 3);
    tio_serial_frames_clear(&f);
}
static void rate_and_framing(void)
{
    TioSerialFrames f; tio_serial_frames_init(&f, 1024, 1000000);
    guint8 bytes[1000] = {0};
    tio_serial_frames_feed(&f, TIO_FRAME_RX, bytes, sizeof bytes, 1);
    tio_serial_frames_sample(&f, 2000000);
    double initial = f.rate[0];
    g_assert_cmpfloat_with_epsilon(initial, 1000 * (1-exp(-1/1.5)), 0.001);
    tio_serial_frames_sample(&f, 2000000); g_assert_cmpfloat(f.rate[0], ==, initial);
    tio_serial_frames_sample(&f, 1000000); g_assert_cmpfloat(f.rate[0], ==, initial);
    tio_serial_frames_sample(&f, 3000000);
    g_assert_cmpfloat(f.rate[0], <, initial); g_assert_cmpfloat(f.rate[0], >, 0);
    g_assert_cmpfloat(tio_serial_frame_bits("8", "none", "1"), ==, 10);
    g_assert_cmpfloat(tio_serial_frame_bits("7", "even", "2"), ==, 11);
    g_assert_cmpfloat(tio_serial_frame_bits("5", "odd", "1.5"), ==, 8.5);
    g_assert_cmpfloat(tio_serial_frame_bits(NULL, NULL, NULL), ==, 10);
    tio_serial_frames_clear(&f);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/w6/display/modes-binary-stamps", modes_binary_and_stamps);
    g_test_add_func("/w6/display/split-alignment", split_and_alignment);
    g_test_add_func("/w6/display/frozen-retention", frozen_retention);
    g_test_add_func("/w6/display/text-lines", text_line_counts);
    g_test_add_func("/w6/display/rate-framing", rate_and_framing);
    return g_test_run();
}
