/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_format.h"
#include <string.h>
static void recovery(void)
{
    TioSerialFormat state;
    tio_serial_format_init(&state, 0);
    g_autoptr(GBytes) first = tio_serial_format(&state, (const guint8 *)"before\033]title", 13,
        FALSE, "24hour", TRUE, 0);
    g_autoptr(GBytes) next = tio_serial_format(&state, (const guint8 *)"\nafter\n", 7,
        FALSE, "24hour", TRUE, 0);
    gsize size;
    const char *bytes = g_bytes_get_data(first, &size);
    g_assert_cmpmem(bytes, size, "before", 6);
    bytes = g_bytes_get_data(next, &size);
    g_assert_cmpmem(bytes, size, "\nafter\n", 7);
}
static void iso8601(void)
{
    TioSerialFormat state;
    tio_serial_format_init(&state, 0);
    g_autoptr(GBytes) out = tio_serial_format(&state, (const guint8 *)"x", 1,
        TRUE, "iso8601", FALSE, 1234567);
    gsize size;
    const char *bytes = g_bytes_get_data(out, &size);
    g_autofree gchar *text = g_strndup(bytes, size);
    char *fraction = strstr(text, ".234567");
    g_assert_nonnull(fraction);
    g_assert_true(fraction[7] == '+' || fraction[7] == '-');
    g_assert_true(g_str_has_suffix(text, "] x"));
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/serial-format/record-recovery", recovery);
    g_test_add_func("/serial-format/iso8601", iso8601);
    return g_test_run();
}
