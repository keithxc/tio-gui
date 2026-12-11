/* SPDX-License-Identifier: GPL-3.0-only */
#include "periodic.h"
#include "payload.h"
#include <string.h>
static void clock_counts(void)
{
    TioPeriodic p = {0};
    tio_periodic_start(&p, 100, 2, 1000);
    g_assert_true(tio_periodic_due(&p, 1000));
    guint64 first = tio_periodic_submit(&p);
    g_assert_cmpuint(p.completed, ==, 0);
    g_assert_false(tio_periodic_due(&p, G_MAXINT64));
    tio_periodic_complete(&p, first + 1, TRUE, 1000);
    g_assert_true(p.pending);
    tio_periodic_complete(&p, first, TRUE, 2000);
    g_assert_cmpuint(p.completed, ==, 1);
    g_assert_false(tio_periodic_due(&p, 101999));
    g_assert_true(tio_periodic_due(&p, 102000));
    guint64 second = tio_periodic_submit(&p);
    tio_periodic_complete(&p, second, TRUE, 103000);
    g_assert_cmpuint(p.completed, ==, 2);
    g_assert_false(tio_periodic_active(&p));
    tio_periodic_complete(&p, second, TRUE, 104000);
    g_assert_cmpuint(p.completed, ==, 2);
}
static void stop_failure(void)
{
    TioPeriodic p = {0};
    tio_periodic_start(&p, 0, 0, 0);
    g_assert_cmpuint(p.interval_ms, ==, 100);
    guint64 token = tio_periodic_submit(&p);
    tio_periodic_stop(&p);
    g_assert_true(tio_periodic_active(&p)); /* interlock until write drains */
    tio_periodic_complete(&p, token, FALSE, 100);
    g_assert_true(p.failed);
    g_assert_cmpuint(p.completed, ==, 0);
    g_assert_false(tio_periodic_active(&p));
    tio_periodic_start(&p, 10, 0, 200);
    token = tio_periodic_submit(&p);
    tio_periodic_abort(&p);
    tio_periodic_start(&p, 10, 0, 300);
    tio_periodic_submit(&p);
    tio_periodic_complete(&p, token, TRUE, 400);
    g_assert_true(p.pending);
    g_assert_cmpuint(p.completed, ==, 0);
    tio_periodic_complete(&p, p.token, TRUE, 500);
    g_assert_true(p.running); /* zero count unlimited */
}
static void bounds_and_stopped_count(void)
{
    TioPeriodic p = {0};
    tio_periodic_start(&p, G_MAXUINT, 0, 0);
    g_assert_cmpuint(p.interval_ms, ==, 3600000);
    guint64 token = tio_periodic_submit(&p);
    tio_periodic_stop(&p);
    g_assert_cmpuint(p.completed, ==, 0);
    tio_periodic_complete(&p, token, TRUE, 100);
    g_assert_cmpuint(p.completed, ==, 1);
    g_assert_false(tio_periodic_active(&p));
    tio_periodic_complete(&p, token, TRUE, 101);
    g_assert_cmpuint(p.completed, ==, 1);
    tio_periodic_start(&p, 1000, 12, 200);
    g_assert_cmpuint(p.interval_ms, ==, 1000);
    for (guint i = 0; i < 12; ++i) {
        token = tio_periodic_submit(&p);
        tio_periodic_complete(&p, token, TRUE, 300 + i);
    }
    g_assert_cmpuint(p.completed, ==, 12);
    g_assert_false(tio_periodic_active(&p));
}
static void checksums(void)
{
    const guint8 sums[] = {0xdd, 0x31};
    for (guint crc = 4; crc <= 5; ++crc) {
        g_autoptr(GByteArray) bytes = tio_payload_build("123456789", FALSE, 3, crc, NULL);
        g_assert_cmpuint(bytes->len, ==, 12);
        g_assert_cmpuint(bytes->data[9], ==, sums[crc - 4]);
        g_assert_cmpmem(bytes->data + 10, 2, "\r\n", 2);
    }
    g_autoptr(GByteArray) binary = tio_payload_build("00 14 FF", TRUE, 0, 4, NULL);
    const guint8 expected[] = {0, 0x14, 0xff, 0x13};
    g_assert_cmpmem(binary->data, binary->len, expected, sizeof expected);
    g_assert_null(tio_payload_build("hi", FALSE, 0, 6, NULL));
}
static void literal_history(void)
{
    const char *text = "\\r\\n\\x00 C:\\users\\串口";
    g_autoptr(GByteArray) bytes = tio_payload_build_literal(text, 3, 0, NULL);
    g_assert_cmpuint(bytes->len, ==, strlen(text) + 2);
    g_assert_cmpmem(bytes->data, strlen(text), text, strlen(text));
    g_assert_cmpmem(bytes->data + strlen(text), 2, "\r\n", 2);
    g_autofree char *large = g_strnfill(65536, '\\');
    g_autoptr(GByteArray) full = tio_payload_build_literal(large, 0, 0, NULL);
    g_assert_cmpuint(full->len, ==, 65536);
    g_autoptr(GByteArray) nul = tio_payload_build("\\x00\\x14", FALSE, 0, 5, NULL);
    const guint8 expected[] = {0, 0x14, 0x14};
    g_assert_cmpmem(nul->data, nul->len, expected, sizeof expected);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/w6/composer/clock-counts", clock_counts);
    g_test_add_func("/w6/composer/stop-failure-stale", stop_failure);
    g_test_add_func("/w6/composer/bounds-stopped-count", bounds_and_stopped_count);
    g_test_add_func("/w6/composer/checksums", checksums);
    g_test_add_func("/w6/composer/literal-history", literal_history);
    return g_test_run();
}
