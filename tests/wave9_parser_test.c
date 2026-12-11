/* SPDX-License-Identifier: GPL-3.0-only */
#include "text_line.h"
#include "payload.h"
#include "serial_format.h"

/* Fixed corpus, every two-way boundary and deterministic varying read sizes.
 * Expected strings describe the supported line editor, not a screen emulator. */
static void line_case(const char *input, const char *expected)
{
    gsize length = strlen(input);
    for (gsize split = 0; split <= length + 16; split++) {
        TioTextLine state = {0};
        g_autoptr(GByteArray) line = g_byte_array_new();
        g_autoptr(GString) out = g_string_new(NULL);
        for (gsize at = 0; at < length;) {
            gsize count = split <= length ? (at < split ? split - at : length - at)
                : MIN(length - at, 1 + (at * 17 + split) % 13);
            for (gsize j = 0; j < count; j++) {
                if (tio_text_line_feed(&state, line, (guint8)input[at++], 128)) {
                    g_string_append_len(out, (char *)line->data, line->len);
                    g_string_append_c(out, '\n');
                    g_byte_array_set_size(line, 0);
                }
                g_assert_cmpuint(line->len, <=, 128);
                g_assert_true(!line->len || g_utf8_validate((char *)line->data, line->len, NULL));
                g_assert_cmpuint(state.pending_len, <=, 4);
            }
        }
        g_assert_cmpstr(out->str, ==, expected);
    }
}
static void ansi_utf8(void)
{
    const char *cases[][2] = {
        {"\033[31mred\033[0m\n", "red\n"},
        {"abcdef\rxy\033[K\n", "xy\n"},
        {"中文abc\r\033[C\033[2@XY\n", "中XY文abc\n"},
        {"abcdef\r\033[2C\033[2PZ\n", "abZf\n"},
        {"abc\r\033[999999999999999999DX\n", "Xbc\n"},
        {"a\033]title\007b\033]x\033\\c\n", "abc\n"},
        {"a\033[31\nb\033]bad\030c\n", "a\nbc\n"},
        {"A\300\257B\355\240\200C\364\220\200\200D\n", "ABCD\n"},
        {"A\342\202X\200B\360\237\n中😀\n", "AXB\n中😀\n"},
        {"a\342\033[32mb\n", "ab\n"},
        {"\033[?25la\n\033[?25hb\n", "a\nb\n"}
    };
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) line_case(cases[i][0], cases[i][1]);
    /* Repeated editing, incomplete UTF-8 and OSC transitions with a fixed oracle. */
    g_autoptr(GString) stream = g_string_new(NULL);
    g_autoptr(GString) want = g_string_new(NULL);
    for (guint i = 0; i < 64; i++) {
        g_string_append(stream, "bad\r\033[2K中\033[32m😀\033[0m\300\257\033]x\007OK\n");
        g_string_append(want, "中😀OK\n");
    }
    line_case(stream->str, want->str);
    g_autofree char *noise = g_strnfill(1200, 'x');
    g_autofree char *long_osc = g_strconcat("\033]", noise, "\nOK\n", NULL);
    /* At 1024 control bytes the parser resumes normal text. */
    TioTextLine state = {0};
    g_autoptr(GByteArray) line = g_byte_array_new();
    for (gsize i = 0; i < strlen(long_osc); i++) {
        if (tio_text_line_feed(&state, line, (guint8)long_osc[i], 128))
            g_byte_array_set_size(line, 0);
        g_assert_cmpuint(line->len, <=, 128);
    }
    g_assert_false(state.osc);
    line_case("\033]unterminated\nOK\n", "\nOK\n");
    g_autofree char *wide = g_strnfill(127, 'a');
    g_autofree char *bounded = g_strconcat(wide, "中\n", NULL);
    g_autofree char *oracle = g_strconcat(wide, "\n", NULL);
    line_case(bounded, oracle);
}
static void format_splits(void)
{
    const char *in = "a\033[31mb\033[0m\033]title\007c\033(Bd\n\033]bad\030OK\n";
    for (gsize split = 0; split <= strlen(in); split++) {
        TioSerialFormat state;
        tio_serial_format_init(&state, 0);
        g_autoptr(GString) out = g_string_new(NULL);
        gsize starts[] = {0, split}, sizes[] = {split, strlen(in) - split};
        for (guint j = 0; j < 2; j++) {
            g_autoptr(GBytes) b = tio_serial_format(&state, (const guint8 *)in + starts[j],
                sizes[j], FALSE, "epoch", TRUE, 0);
            gsize n; const char *data = g_bytes_get_data(b, &n);
            g_string_append_len(out, data, n);
        }
        g_assert_cmpstr(out->str, ==, "abcd\nOK\n");
    }
}
/* Serial reads can end anywhere, including inside a control sequence. The
 * final bytes and parser state must be independent of read boundaries. */
static void generated_streams(void)
{
    const guint32 seed = 0x9b2026;
    g_autoptr(GRand) rng = g_rand_new_with_seed(seed);
    const guint8 controls[] = {27, '[', ']', 'm', ';', '0', '\r', '\n', 7, 24, 26, 0};
    for (guint sample = 0; sample < 512; ++sample) {
        guint8 input[256];
        gsize length = (gsize)g_rand_int_range(rng, 1, sizeof input + 1);
        for (gsize i = 0; i < length; ++i)
            input[i] = g_rand_boolean(rng) ? controls[g_rand_int_range(rng, 0, G_N_ELEMENTS(controls))]
                                           : (guint8)g_rand_int(rng);
        TioSerialFormat whole, parts;
        tio_serial_format_init(&whole, 0);
        tio_serial_format_init(&parts, 0);
        g_autoptr(GBytes) expected = tio_serial_format(&whole, input, length, FALSE, "epoch", TRUE, 0);
        g_autoptr(GByteArray) joined = g_byte_array_new();
        for (gsize at = 0; at < length;) {
            gsize step = (gsize)g_rand_int_range(rng, 1, 18);
            gsize count = MIN(step, length - at);
            g_autoptr(GBytes) chunk = tio_serial_format(&parts, input + at, count, FALSE, "epoch", TRUE, 0);
            gsize size;
            const guint8 *data = g_bytes_get_data(chunk, &size);
            if (size) g_byte_array_append(joined, data, (guint)size);
            at += count;
        }
        g_autoptr(GBytes) actual = g_byte_array_free_to_bytes(g_steal_pointer(&joined));
        g_assert_true(g_bytes_equal(actual, expected));
        g_assert_cmpuint(parts.escape, ==, whole.escape);
        g_assert_cmpint(parts.line_start, ==, whole.line_start);
    }
}
static void payload_oracles(void)
{
    /* Published check vector 123456789: CRC8/ATM, MODBUS, ISO-HDLC,
     * plus independent arithmetic SUM8 and XOR results. */
    const guint8 tails[][4] = {{0}, {0xf4}, {0x37,0x4b}, {0x26,0x39,0xf4,0xcb}, {0xdd}, {0x31}};
    const guint sizes[] = {0,1,2,4,1,1};
    for (guint mode = 0; mode < 3; mode++)
        for (guint crc = 0; crc < 6; crc++)
            for (guint ending = 0; ending < 4; ending++) {
                const char *text = mode == 1 ? "31\t32 333435 36\n373839" : "123456789";
                g_autoptr(GByteArray) bytes = mode == 2 ? tio_payload_build_literal(text, ending, crc, NULL)
                    : tio_payload_build(text, mode == 1, ending, crc, NULL);
                guint8 expected[15] = "123456789"; guint n = 9;
                memcpy(expected + n, tails[crc], sizes[crc]); n += sizes[crc];
                if (ending >= 2) expected[n++] = '\r';
                if (ending == 1 || ending == 3) expected[n++] = '\n';
                g_assert_nonnull(bytes); g_assert_cmpmem(bytes->data, bytes->len, expected, n);
            }
    const guint8 empty_crc[][4] = {{0}, {0}, {255,255}, {0,0,0,0}, {0}, {0}};
    for (guint crc = 0; crc < 6; crc++) {
        g_autoptr(GByteArray) empty = tio_payload_build("", FALSE, 0, crc, NULL);
        g_assert_cmpmem(empty->data, empty->len, empty_crc[crc], sizes[crc]);
    }
    const guint8 raw[] = {0,255,13,10,9,27,92};
    g_autoptr(GByteArray) escaped = tio_payload_build("\\x00\\xFF\\r\\n\\t\\e\\\\", FALSE, 0, 0, NULL);
    g_assert_cmpmem(escaped->data, escaped->len, raw, sizeof raw);
    const char *bad[] = {"\\", "\\q", "\\x", "\\x0", "\\xGG"};
    for (guint i = 0; i < G_N_ELEMENTS(bad); i++) {
        g_autoptr(GError) error = NULL;
        g_assert_null(tio_payload_build(bad[i], FALSE, 0, 0, &error)); g_assert_nonnull(error);
    }
    const char *hex_bad[] = {"0", "0x12", "AA:B1", "F F", "GG", "01 2"};
    for (guint i = 0; i < G_N_ELEMENTS(hex_bad); i++)
        g_assert_null(tio_payload_build(hex_bad[i], TRUE, 0, 0, NULL));
    g_autofree char *limit = g_strnfill(65536, 'a');
    g_autofree char *over = g_strnfill(65537, 'a');
    g_autoptr(GByteArray) b = tio_payload_build(limit, FALSE, 0, 0, NULL);
    g_assert_cmpuint(b->len, ==, 65536);
    g_assert_null(tio_payload_build(over, FALSE, 0, 0, NULL));
    g_assert_null(tio_payload_build("x", FALSE, 4, 0, NULL));
    g_assert_null(tio_payload_build("x", FALSE, 0, 6, NULL));
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/wave9/parser/ansi-utf8-splits", ansi_utf8);
    g_test_add_func("/wave9/parser/format-splits", format_splits);
    g_test_add_func("/wave9/parser/generated-streams", generated_streams);
    g_test_add_func("/wave9/parser/payload-oracles", payload_oracles);
    return g_test_run();
}
