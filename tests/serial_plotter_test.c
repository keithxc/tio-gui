/* SPDX-License-Identifier: GPL-3.0-only */
#include "serial_plotter_core.h"
#include <float.h>
#include <math.h>
#include <string.h>
#include <locale.h>
#ifdef TIO_PLOTTER_TEST_UI
#include "serial_plotter_private.h"
#include "retro_theme.h"
#endif

static guint feed(TioPlotterModel *m, const char *s, gint64 now)
{
    return tio_plotter_model_feed(m, (const guint8 *)s, strlen(s), now);
}

static TioPlotterSample sample(TioPlotterModel *m, guint i)
{
    TioPlotterSample s;
    g_assert_true(tio_plotter_model_get(m, i, &s));
    return s;
}

static void numeric_syntax(void)
{
    g_autoptr(TioPlotterModel) m = tio_plotter_model_new(16);
    g_assert_cmpuint(feed(m, "1, 2, -3, +4.5, .6, 7e-2\r\n", 100), ==, 1);
    TioPlotterSample s = sample(m, 0);
    g_assert_cmpuint(s.mask, ==, 63);
    const double expected[] = {1, 2, -3, 4.5, .6, .07};
    for (guint i = 0; i < 6; ++i) g_assert_cmpfloat_with_epsilon(s.value[i], expected[i], 1e-12);
    g_assert_cmpuint(feed(m, "8\t9 10;11;12,13\n  -2.5E+2 \n\n\t \r", 200), ==, 2);
    s = sample(m, 1);
    for (guint i = 0; i < 6; ++i) g_assert_cmpfloat(s.value[i], ==, 8 + i);
    s = sample(m, 2);
    g_assert_cmpuint(s.mask, ==, 1);
    g_assert_cmpfloat(s.value[0], ==, -250);
    g_assert_cmpstr(tio_plotter_model_name(m, 5), ==, "Channel 6");
    g_assert_cmpuint(tio_plotter_model_stats(m).rejected, ==, 0);
}

static void named_channels(void)
{
    g_autoptr(TioPlotterModel) m = tio_plotter_model_new(16);
    g_assert_cmpuint(feed(m, "temp: 23.5 humidity=48 pressure : 1000\n", 0), ==, 1);
    g_assert_cmpuint(feed(m, "pressure=990,temp=24\n", 1), ==, 1);
    g_assert_cmpstr(tio_plotter_model_name(m, 0), ==, "temp");
    g_assert_cmpstr(tio_plotter_model_name(m, 1), ==, "humidity");
    g_assert_cmpstr(tio_plotter_model_name(m, 2), ==, "pressure");
    TioPlotterSample s = sample(m, 1);
    g_assert_cmpuint(s.mask, ==, 5);
    g_assert_cmpfloat(s.value[0], ==, 24);
    g_assert_cmpfloat(s.value[2], ==, 990);
    g_assert_cmpuint(feed(m, "温度:25 a.b=2 units[V]:.5\n", 2), ==, 1);
    g_assert_cmpstr(tio_plotter_model_name(m, 3), ==, "温度");
    g_assert_cmpuint(tio_plotter_model_stats(m).channels, ==, 6);
    g_assert_cmpuint(feed(m, "seventh=7\n", 3), ==, 0);
    g_assert_cmpuint(tio_plotter_model_stats(m).channels, ==, 6);
    g_assert_cmpuint(feed(m, "温度:26 temp=30\n", 4), ==, 1);
    s = sample(m, 3);
    g_assert_cmpuint(s.mask, ==, 9);
}

static void rejected_lines(void)
{
    static const char *bad[] = {
        "NaN\n", "inf\n", "-Infinity\n", "1e9999\n", "0x1p2\n", "1x\n",
        "1e\n", "1e+\n", "+\n", ".\n", "1,\n", ",1\n", "1,,2\n",
        "1; ;2\n", "1,2,3,4,5,6,7\n", "temp:1 temp:2\n", "new:1 2\n",
        "1 new:2\n", "new=1 another=no\n", "DEBUG temp:25\n", "a=1b=2\n",
        "=3\n", "name:\n", "new=1 :2\n", "new=1\xff:2\n",
        "\xc2\xa0:1\n", "\xef\xbb\xbf:1\n"
    };
    g_autoptr(TioPlotterModel) m = tio_plotter_model_new(16);
    feed(m, "existing:3\n", 0);
    g_autofree char *before = tio_plotter_model_csv(m);
    for (guint i = 0; i < G_N_ELEMENTS(bad); ++i) {
        g_assert_cmpuint(feed(m, bad[i], 1), ==, 0);
        g_autofree char *after = tio_plotter_model_csv(m);
        g_assert_cmpstr(after, ==, before);
        g_assert_cmpuint(tio_plotter_model_stats(m).rejected, ==, i + 1);
    }
    g_autofree char *long_name = g_strnfill(TIO_PLOTTER_NAME_BYTES, 'a');
    g_autofree char *record = g_strconcat(long_name, ":1\n", NULL);
    g_assert_cmpuint(feed(m, record, 2), ==, 0);
    g_assert_cmpuint(tio_plotter_model_stats(m).channels, ==, 1);
    g_assert_cmpuint(feed(m, "existing:4\n", 3), ==, 1);
    g_assert_cmpfloat(sample(m, 1).value[0], ==, 4);
}

static void chunks_and_crlf(void)
{
    const char *text = "a:1,b:-2.5e-2\r\nb:9 a:2\na:3\rb:4\r\n";
    g_autoptr(TioPlotterModel) expected = tio_plotter_model_new(16);
    g_assert_cmpuint(feed(expected, text, 0), ==, 4);
    g_autofree char *csv = tio_plotter_model_csv(expected);
    for (gsize cut = 0; cut <= strlen(text); ++cut) {
        g_autoptr(TioPlotterModel) m = tio_plotter_model_new(16);
        tio_plotter_model_feed(m, (const guint8 *)text, cut, 0);
        tio_plotter_model_feed(m, (const guint8 *)text + cut, strlen(text) - cut, 0);
        g_autofree char *actual = tio_plotter_model_csv(m);
        g_assert_cmpstr(actual, ==, csv);
    }
    g_autoptr(TioPlotterModel) bytes = tio_plotter_model_new(16);
    for (gsize i = 0; i < strlen(text); ++i)
        tio_plotter_model_feed(bytes, (const guint8 *)text + i, 1, 0);
    g_autofree char *actual = tio_plotter_model_csv(bytes);
    g_assert_cmpstr(actual, ==, csv);
    g_assert_cmpuint(tio_plotter_model_stats(bytes).pending, ==, 0);
    feed(bytes, "a:123", 0);
    g_assert_cmpuint(tio_plotter_model_stats(bytes).count, ==, 4);
    g_assert_cmpuint(tio_plotter_model_stats(bytes).pending, ==, 5);
    g_assert_cmpuint(feed(bytes, ".5\n", 0), ==, 1);
    g_assert_cmpfloat(sample(bytes, 4).value[0], ==, 123.5);
}

static void bounds_and_binary(void)
{
    g_autoptr(TioPlotterModel) m = tio_plotter_model_new(8);
    g_autofree char *line = g_strnfill(TIO_PLOTTER_MAX_LINE, ' ');
    line[TIO_PLOTTER_MAX_LINE - 1] = '7';
    feed(m, line, 0);
    g_assert_cmpuint(tio_plotter_model_stats(m).pending, ==, TIO_PLOTTER_MAX_LINE);
    g_assert_cmpuint(feed(m, "\n", 0), ==, 1);
    g_assert_cmpfloat(sample(m, 0).value[0], ==, 7);
    feed(m, line, 1);
    g_assert_cmpuint(feed(m, "8garbage\n9\n", 1), ==, 1);
    TioPlotterStats stats = tio_plotter_model_stats(m);
    g_assert_cmpuint(stats.overlong, ==, 1);
    g_assert_cmpuint(stats.rejected, ==, 1);
    const guint8 binary[] = {'1', 0, '2', '\n', '3', 0x1b, '4', '\n', '5', 127, '\n', '6', '\n'};
    g_assert_cmpuint(tio_plotter_model_feed(m, binary, sizeof binary, 2), ==, 1);
    g_assert_cmpuint(tio_plotter_model_stats(m).rejected, ==, 4);
    g_assert_cmpfloat(sample(m, 2).value[0], ==, 6);
    g_autofree guint8 *burst = g_malloc0(1024 * 1024);
    memset(burst, '9', 1024 * 1024);
    tio_plotter_model_feed(m, burst, 1024 * 1024, 3);
    stats = tio_plotter_model_stats(m);
    g_assert_cmpuint(stats.pending, ==, 0);
    g_assert_cmpuint(stats.count, ==, 3);
    g_assert_cmpuint(stats.overlong, ==, 2);
    g_assert_cmpuint(feed(m, "\n8\n", 4), ==, 1);
    g_assert_cmpfloat(sample(m, 3).value[0], ==, 8);
}

static void ring_and_stress(void)
{
    g_autoptr(TioPlotterModel) m = tio_plotter_model_new(G_MAXUINT);
    for (guint i = 0; i < 100000; ++i) {
        char line[100];
        g_snprintf(line, sizeof line, "%u,%u,%u,%u,%u,%u\n", i, i + 1, i + 2, i + 3, i + 4, i + 5);
        g_assert_cmpuint(feed(m, line, (gint64)i * 1000), ==, 1);
    }
    TioPlotterStats stats = tio_plotter_model_stats(m);
    g_assert_cmpuint(stats.count, ==, TIO_PLOTTER_MAX_POINTS);
    g_assert_cmpuint(stats.accepted, ==, 100000);
    g_assert_cmpuint(stats.rejected, ==, 0);
    TioPlotterSample s = sample(m, 0);
    g_assert_cmpuint(s.sequence, ==, 100000 - TIO_PLOTTER_MAX_POINTS + 1);
    g_assert_cmpfloat(s.value[0], ==, 100000 - TIO_PLOTTER_MAX_POINTS);
    s = sample(m, TIO_PLOTTER_MAX_POINTS - 1);
    g_assert_cmpuint(s.sequence, ==, 100000);
    g_assert_cmpfloat(s.value[5], ==, 100004);
    g_assert_false(tio_plotter_model_get(m, TIO_PLOTTER_MAX_POINTS, &s));
    g_autoptr(TioPlotterModel) one = tio_plotter_model_new(0);
    feed(one, "1\n2\n3\n", 0);
    g_assert_cmpuint(tio_plotter_model_stats(one).count, ==, 1);
    g_assert_cmpfloat(sample(one, 0).value[0], ==, 3);
}

static void freeze_clear_and_sessions(void)
{
    g_autoptr(TioPlotterModel) a = tio_plotter_model_new(8);
    g_autoptr(TioPlotterModel) b = tio_plotter_model_new(8);
    feed(a, "temp:12\nold:9", 1000);
    tio_plotter_model_freeze(a, TRUE);
    g_assert_cmpuint(tio_plotter_model_stats(a).pending, ==, 0);
    g_assert_cmpuint(feed(a, "9\ntemp:100\n", 2000), ==, 0);
    feed(b, "other:42\n", 1000);
    g_assert_cmpstr(tio_plotter_model_name(b, 0), ==, "other");
    g_assert_cmpstr(tio_plotter_model_name(a, 0), ==, "temp");
    tio_plotter_model_freeze(a, FALSE);
    feed(a, "temp:13\n", 3000);
    g_assert_cmpuint(tio_plotter_model_stats(a).count, ==, 2);
    g_assert_cmpfloat(sample(a, 1).value[0], ==, 13);
    feed(a, "temp:999", 4000);
    tio_plotter_model_discard_pending(a);
    feed(a, "temp:14\n", 5000);
    g_assert_cmpfloat(sample(a, 2).value[0], ==, 14);
    tio_plotter_model_freeze(a, TRUE);
    tio_plotter_model_clear(a);
    TioPlotterStats stats = tio_plotter_model_stats(a);
    g_assert_cmpuint(stats.count, ==, 0);
    g_assert_cmpuint(stats.channels, ==, 0);
    g_assert_cmpuint(stats.accepted, ==, 0);
    g_assert_cmpuint(stats.pending, ==, 0);
    g_assert_true(stats.frozen);
    tio_plotter_model_freeze(a, FALSE);
    feed(a, "fresh:8\n", 9000);
    g_assert_cmpstr(tio_plotter_model_name(a, 0), ==, "fresh");
    g_assert_cmpfloat(sample(a, 0).seconds, ==, 0);
    g_assert_cmpuint(sample(a, 0).sequence, ==, 1);
    g_assert_cmpuint(tio_plotter_model_stats(b).count, ==, 1);
}

static void freeze_mid_record(void)
{
    g_autoptr(TioPlotterModel) m = tio_plotter_model_new(16);
    feed(m, "a:1\na:12", 0);
    tio_plotter_model_freeze(m, TRUE);
    tio_plotter_model_freeze(m, FALSE);
    g_assert_cmpuint(feed(m, "34\na:2\n", 1), ==, 1);
    g_assert_cmpfloat(sample(m, 1).value[0], ==, 2);

    tio_plotter_model_freeze(m, TRUE);
    feed(m, "a:999\na:56", 2);
    tio_plotter_model_freeze(m, FALSE);
    g_assert_cmpuint(feed(m, "78\r\na:3\n", 3), ==, 1);
    g_assert_cmpfloat(sample(m, 2).value[0], ==, 3);

    /* A delimiter received while frozen allows the very next full record. */
    feed(m, "a:4", 4);
    tio_plotter_model_freeze(m, TRUE);
    feed(m, "2\r", 5);
    feed(m, "\n", 6);
    tio_plotter_model_freeze(m, FALSE);
    g_assert_cmpuint(feed(m, "a:5\n", 7), ==, 1);
    /* Repeated freeze notifications must not lose partial-record alignment. */
    tio_plotter_model_freeze(m, TRUE);
    feed(m, "123", 8);
    tio_plotter_model_freeze(m, TRUE);
    tio_plotter_model_freeze(m, FALSE);
    g_assert_cmpuint(feed(m, "4\n6\n", 9), ==, 1);
    g_assert_cmpfloat(sample(m, 4).value[0], ==, 6);
    g_assert_cmpuint(tio_plotter_model_stats(m).rejected, ==, 0);
    g_assert_cmpuint(tio_plotter_model_stats(m).accepted, ==, 5);
}

static void numeric_underflow(void)
{
    g_autoptr(TioPlotterModel) m = tio_plotter_model_new(16);
    const char *bad[] = {"1e-9999\n", "-1e-9999\n", "fresh:1e-9999\n"};
    for (guint i = 0; i < G_N_ELEMENTS(bad); ++i)
        g_assert_cmpuint(feed(m, bad[i], 0), ==, 0);
    g_assert_cmpuint(tio_plotter_model_stats(m).channels, ==, 0);
    char line[128], tiny[G_ASCII_DTOSTR_BUF_SIZE];
    double smallest = nextafter(0.0, 1.0);
    g_ascii_dtostr(tiny, sizeof tiny, smallest);
    g_snprintf(line, sizeof line, "%s,-%s,0e-9999,-0e-9999\n", tiny, tiny);
    g_assert_cmpuint(feed(m, line, 1), ==, 1);
    TioPlotterSample s = sample(m, 0);
    g_assert_cmpfloat(s.value[0], ==, smallest);
    g_assert_cmpfloat(s.value[1], ==, -smallest);
    g_assert_cmpfloat(s.value[2], ==, 0);
    g_assert_cmpfloat(s.value[3], ==, 0);
    g_assert_true(signbit(s.value[3]));
}

static void arrival_time(void)
{
    g_autoptr(TioPlotterModel) m = tio_plotter_model_new(8);
    feed(m, "broken\n1", 0);
    feed(m, "\n2\n", 1000000);
    g_assert_cmpfloat(sample(m, 0).seconds, ==, 0);
    g_assert_cmpfloat(sample(m, 1).seconds, ==, 0);
    feed(m, "3\n", 2000000);
    feed(m, "4\n", 1500000);
    g_assert_cmpfloat(sample(m, 2).seconds, ==, 1);
    g_assert_cmpfloat(sample(m, 3).seconds, ==, 1);
    g_assert_cmpuint(tio_plotter_model_feed(m, NULL, 0, 0), ==, 0);
    feed(m, "5\n", G_MAXINT64);
    g_assert_true(isfinite(sample(m, 4).seconds));
    g_assert_cmpfloat(sample(m, 4).seconds, >, 1);
}

static void ranges_and_extremes(void)
{
    g_autoptr(TioPlotterModel) m = tio_plotter_model_new(16);
    double low, high;
    g_assert_false(tio_plotter_model_range(m, 63, 10, &low, &high));
    g_assert_cmpfloat(low, <, high);
    feed(m, "a:0,b:100\na:2,b:200\na:4\n", 0);
    g_assert_true(tio_plotter_model_range(m, 1, 16, &low, &high));
    g_assert_cmpfloat_with_epsilon(low, -.2, 1e-12);
    g_assert_cmpfloat_with_epsilon(high, 4.2, 1e-12);
    g_assert_true(tio_plotter_model_range(m, 2, 16, &low, &high));
    g_assert_cmpfloat_with_epsilon(low, 95, 1e-12);
    g_assert_cmpfloat_with_epsilon(high, 205, 1e-12);
    g_assert_true(tio_plotter_model_range(m, 1, 1, &low, &high));
    g_assert_cmpfloat(low, <, 4); g_assert_cmpfloat(high, >, 4);
    g_assert_false(tio_plotter_model_range(m, 0, 16, &low, &high));
    g_assert_false(tio_plotter_model_range(m, 2, 1, &low, &high));
    tio_plotter_model_clear(m);
    char extreme[200];
    g_snprintf(extreme, sizeof extreme, "%.17g\n%.17g\n", -DBL_MAX, DBL_MAX);
    g_assert_cmpuint(feed(m, extreme, 0), ==, 2);
    g_assert_true(tio_plotter_model_range(m, 1, 16, &low, &high));
    g_assert_true(isfinite(low)); g_assert_true(isfinite(high));
    g_assert_cmpfloat(low, <, high);
    g_assert_cmpfloat(tio_plotter_fraction(0, low, high), ==, .5);
    g_assert_cmpfloat(tio_plotter_fraction(-DBL_MAX, low, high), ==, 0);
    g_assert_cmpfloat(tio_plotter_fraction(DBL_MAX, low, high), ==, 1);
    g_assert_cmpfloat(tio_plotter_fraction(99, -1, 1), ==, 1);
    g_assert_cmpfloat(tio_plotter_fraction(-99, -1, 1), ==, 0);
    g_assert_cmpfloat(tio_plotter_fraction(NAN, -1, 1), ==, .5);
    g_assert_cmpfloat(tio_plotter_fraction(0, 1, 1), ==, .5);
    for (guint i = 0; i < 2; ++i) {
        tio_plotter_model_clear(m);
        g_snprintf(extreme, sizeof extreme, "%.17g\n", i ? DBL_MAX : -DBL_MAX);
        feed(m, extreme, 0);
        g_assert_true(tio_plotter_model_range(m, 1, 16, &low, &high));
        g_assert_true(isfinite(low)); g_assert_true(isfinite(high));
        g_assert_cmpfloat(low, <, high);
    }
}

static void darwin_finite_extremes(void)
{
    /* On Apple arm64 LDBL_MANT_DIG == DBL_MANT_DIG: do all expectations in
     * double so wider long double cannot conceal an overflowing subtraction. */
    g_autoptr(TioPlotterModel) m = tio_plotter_model_new(8);
    g_assert_cmpuint(feed(m, "-1e308\n0\n1e308\n", 0), ==, 3);
    double low, high;
    g_assert_true(tio_plotter_model_range(m, 1, 8, &low, &high));
    g_assert_true(isfinite(low)); g_assert_true(isfinite(high));
    g_assert_cmpfloat(low, <, -1e308); g_assert_cmpfloat(high, >, 1e308);
    g_assert_cmpfloat_with_epsilon(low / 1e308, -1.1, 1e-14);
    g_assert_cmpfloat_with_epsilon(high / 1e308, 1.1, 1e-14);
    for (guint i = 0; i < 3; ++i) {
        double f = tio_plotter_fraction(sample(m, i).value[0], low, high);
        g_assert_true(isfinite(f));
        g_assert_cmpfloat(f, >, 0); g_assert_cmpfloat(f, <, 1);
        g_assert_cmpfloat_with_epsilon(f, (1.0 + ((double)i - 1) / 1.1) / 2, 1e-14);
    }
    double tiny = nextafter(0.0, 1.0);
    g_assert_cmpfloat(tio_plotter_fraction(0, -tiny, tiny), ==, .5);
    g_assert_cmpfloat(tio_plotter_fraction(tiny, 0, 2 * tiny), ==, .5);
    g_assert_cmpfloat(tio_plotter_fraction(DBL_MAX, -tiny, tiny), ==, 1);
    g_assert_cmpfloat(tio_plotter_fraction(-DBL_MAX, -tiny, tiny), ==, 0);
    g_assert_cmpfloat(tio_plotter_fraction(nextafter(DBL_MAX, 0),
        nextafter(DBL_MAX, 0), DBL_MAX), ==, 0);
}

static void csv_snapshot(void)
{
    g_autoptr(TioPlotterModel) m = tio_plotter_model_new(2);
    feed(m, "a\"b:1.25,c:2\nc:3\n", 1000000);
    g_autofree char *csv = tio_plotter_model_csv(m);
    g_assert_cmpstr(csv, ==, "sample,time_s,\"a\"\"b\",\"c\"\r\n1,0,1.25,2\r\n2,0,,3\r\n");
    feed(m, "a\"b:4\n", 2000000);
    g_autofree char *evicted = tio_plotter_model_csv(m);
    g_assert_cmpstr(evicted, ==, "sample,time_s,\"a\"\"b\",\"c\"\r\n2,0,,3\r\n3,1,4,\r\n");
    /* Previously captured bytes stay immutable while RX changes the ring. */
    g_assert_nonnull(strstr(csv, "1,0,1.25,2"));
    const char *old_locale = setlocale(LC_NUMERIC, NULL);
    g_autofree char *saved = g_strdup(old_locale);
    const char *candidates[] = {"de_DE.UTF-8", "fr_FR.UTF-8", "de_DE", "fr_FR"};
    for (guint i = 0; i < G_N_ELEMENTS(candidates); ++i) {
        if (!setlocale(LC_NUMERIC, candidates[i])) continue;
        g_autofree char *localized = tio_plotter_model_csv(m);
        g_assert_cmpstr(localized, ==, evicted);
        g_assert_cmpuint(feed(m, "a\"b:1.25\n", 3000000), ==, 1);
        break;
    }
    setlocale(LC_NUMERIC, saved);
    tio_plotter_model_clear(m);
    feed(m, "+SUM(1):2,-1:3,@SUM(1):4,\xef\xbb\xbf+SUM(2):5,\xc2\xa0-SUM(2):6,a\"b:7\n", 0);
    g_autofree char *formula = tio_plotter_model_csv(m);
    g_assert_true(g_str_has_prefix(formula,
        "sample,time_s,\"'+SUM(1)\",\"'-1\",\"'@SUM(1)\",\"'\xef\xbb\xbf+SUM(2)\",\"'\xc2\xa0-SUM(2)\",\"a\"\"b\"\r\n"));
}

static void randomized_chunk_invariance(void)
{
    GString *input = g_string_new("a:0,b:0,c:0\n");
    for (guint i = 1; i < 1000; ++i) {
        if (i % 7 == 0) g_string_append(input, "bad\n");
        g_string_append_printf(input, "c:%u,a:%u,b:-%u\r\n", i + 2, i, i + 1);
    }
    g_autoptr(TioPlotterModel) whole = tio_plotter_model_new(127);
    feed(whole, input->str, 0);
    g_autofree char *expected = tio_plotter_model_csv(whole);
    for (guint seed = 0; seed < 12; ++seed) {
        GRand *random = g_rand_new_with_seed(seed);
        g_autoptr(TioPlotterModel) split = tio_plotter_model_new(127);
        for (gsize pos = 0; pos < input->len;) {
            gsize wanted = (gsize)g_rand_int_range(random, 1, 38);
            gsize n = MIN(wanted, input->len - pos);
            tio_plotter_model_feed(split, (const guint8 *)input->str + pos, n, 0);
            pos += n;
        }
        g_autofree char *actual = tio_plotter_model_csv(split);
        g_assert_cmpstr(actual, ==, expected);
        g_assert_cmpuint(tio_plotter_model_stats(split).rejected, ==, tio_plotter_model_stats(whole).rejected);
        g_rand_free(random);
    }
    g_string_free(input, TRUE);
}

#ifdef TIO_PLOTTER_TEST_UI
static void ui_lifecycle_and_render(void)
{
    if (!gtk_init_check()) { g_test_skip("GTK display unavailable"); return; }
    GtkWidget *host = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    GtkWidget *other = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    tio_plotter_feed(host, (const guint8 *)"99\n", 3);
    GtkWindow *window = tio_plotter_open(host, NULL);
    g_assert_cmpstr(gtk_window_get_title(window), ==, "Telemetry Plotter");
    g_assert_true(gtk_window_get_modal(window));
    g_assert_true(tio_plotter_open(host, NULL) == window);
    TioPlotterView *v = g_object_get_data(G_OBJECT(window), "tio-serial-plotter-view");
    for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c)
        g_assert_false(gtk_widget_get_visible(gtk_widget_get_parent(GTK_WIDGET(v->channel[c]))));
    tio_plotter_feed(host, (const guint8 *)"a:1,b:2\n", 8);
    g_assert_cmpuint(tio_plotter_model_stats(v->model).count, ==, 1);
    GtkWindow *second = tio_plotter_open(other, NULL);
    TioPlotterView *w = g_object_get_data(G_OBJECT(second), "tio-serial-plotter-view");
    g_assert_true(window != second);
    g_assert_cmpuint(tio_plotter_model_stats(w->model).count, ==, 0);
    gtk_check_button_set_active(v->freeze, TRUE);
    tio_plotter_feed(host, (const guint8 *)"a:3\n", 4);
    g_assert_cmpuint(tio_plotter_model_stats(v->model).count, ==, 1);
    gtk_check_button_set_active(v->freeze, FALSE);
    g_assert_cmpstr(gtk_check_button_get_label(v->channel[0]), ==, "a");
    g_assert_cmpstr(gtk_check_button_get_label(v->channel[1]), ==, "b");
    for (guint c = 0; c < TIO_PLOTTER_CHANNELS; ++c)
        g_assert_cmpint(gtk_widget_get_visible(gtk_widget_get_parent(GTK_WIDGET(v->channel[c]))), ==, c < 2);
    const int sizes[][2] = {{120, 100}, {680, 400}, {1280, 720}};
    for (guint i = 0; i < G_N_ELEMENTS(sizes); ++i) {
        cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sizes[i][0], sizes[i][1]);
        cairo_t *cr = cairo_create(surface);
        v->pointer = TRUE; v->pointer_x = 100; v->pointer_y = 100;
        tio_plotter_render(v, cr, sizes[i][0], sizes[i][1], TRUE);
        g_assert_cmpint(cairo_status(cr), ==, CAIRO_STATUS_SUCCESS);
        cairo_destroy(cr); cairo_surface_destroy(surface);
    }
    g_autoptr(TioPlotterModel) extremes = tio_plotter_model_new(8);
    feed(extremes, "a:-1e308,b:1e308\na:0,b:0\na:1e308,b:-1e308\n", 0);
    TioPlotterModel *saved_model = v->model;
    v->model = extremes;
    tio_retro_install_css();
    for (guint dark = 0; dark < 2; ++dark) {
        tio_retro_sync_palette(dark ? "dark" : "light");
        for (guint i = 0; i < G_N_ELEMENTS(sizes); ++i) {
            cairo_surface_t *surface = cairo_recording_surface_create(CAIRO_CONTENT_COLOR_ALPHA, NULL);
            cairo_t *cr = cairo_create(surface);
            tio_plotter_render(v, cr, sizes[i][0], sizes[i][1], TRUE);
            g_assert_cmpint(cairo_status(cr), ==, CAIRO_STATUS_SUCCESS);
            double x, y, w, h;
            cairo_recording_surface_ink_extents(surface, &x, &y, &w, &h);
            g_assert_true(isfinite(x) && isfinite(y) && isfinite(w) && isfinite(h));
            cairo_destroy(cr); cairo_surface_destroy(surface);
        }
    }
    v->model = saved_model;
    double low, high;
    g_assert_true(tio_plotter_model_range(extremes, 63, 8, &low, &high));
    for (guint i = 0; i < 3; ++i) {
        TioPlotterSample s = sample(extremes, i);
        for (guint c = 0; c < 2; ++c) {
            double y = tio_plotter_point_y(s.value[c], low, high, 12, 300);
            g_assert_true(isfinite(y));
            g_assert_cmpfloat(y, >=, 12); g_assert_cmpfloat(y, <=, 312);
        }
    }
    double tiny = nextafter(0.0, 1.0);
    g_assert_cmpfloat(tio_plotter_point_y(0, -tiny, tiny, 12, 300), ==, 162);
    g_assert_true(isfinite(tio_plotter_point_y(DBL_MAX, -tiny, tiny, 12, 300)));
    g_assert_true(isfinite(tio_plotter_point_y(-DBL_MAX, -tiny, tiny, 12, 300)));
    const guint32 colors[] = {0xF06936, 0xD69D37, 0x79917A, 0x70899B, 0xAB8848, 0xD77B68};
    for (guint c = 0; c < G_N_ELEMENTS(colors); ++c) {
        cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 16, 12);
        cairo_t *cr = cairo_create(surface);
        tio_plotter_swatch(NULL, cr, 16, 12, GUINT_TO_POINTER(c));
        cairo_surface_flush(surface);
        const guint32 *row = (const guint32 *)(cairo_image_surface_get_data(surface) +
            6 * cairo_image_surface_get_stride(surface));
        g_assert_cmphex(row[8], ==, 0xFF000000u | colors[c]);
        cairo_destroy(cr); cairo_surface_destroy(surface);
    }
    tio_plotter_feed(host, (const guint8 *)"a:12", 4);
    gtk_window_destroy(window);
    tio_plotter_feed(host, (const guint8 *)"9\n", 2);
    window = tio_plotter_open(host, NULL);
    v = g_object_get_data(G_OBJECT(window), "tio-serial-plotter-view");
    tio_plotter_feed(host, (const guint8 *)"a:4\n", 4);
    g_assert_cmpuint(tio_plotter_model_stats(v->model).count, ==, 2);
    g_assert_cmpfloat(sample(v->model, 1).value[0], ==, 4);
    GWeakRef weak; g_weak_ref_init(&weak, window);
    g_object_unref(host);
    g_autoptr(GtkWindow) gone = g_weak_ref_get(&weak);
    g_assert_true(!gone || !gtk_window_get_child(gone));
    g_weak_ref_clear(&weak);
    g_object_unref(other);
}
#endif

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/plotter/numeric-syntax", numeric_syntax);
    g_test_add_func("/plotter/named-channels", named_channels);
    g_test_add_func("/plotter/rejected-atomic", rejected_lines);
    g_test_add_func("/plotter/chunks-crlf", chunks_and_crlf);
    g_test_add_func("/plotter/bounds-binary", bounds_and_binary);
    g_test_add_func("/plotter/ring-stress", ring_and_stress);
    g_test_add_func("/plotter/freeze-clear-sessions", freeze_clear_and_sessions);
    g_test_add_func("/plotter/freeze-mid-record", freeze_mid_record);
    g_test_add_func("/plotter/numeric-underflow", numeric_underflow);
    g_test_add_func("/plotter/arrival-time", arrival_time);
    g_test_add_func("/plotter/ranges-extremes", ranges_and_extremes);
    g_test_add_func("/plotter/darwin-finite-extremes", darwin_finite_extremes);
    g_test_add_func("/plotter/csv-snapshot", csv_snapshot);
    g_test_add_func("/plotter/random-chunks", randomized_chunk_invariance);
#ifdef TIO_PLOTTER_TEST_UI
    g_test_add_func("/plotter/ui-lifecycle-render", ui_lifecycle_and_render);
#endif
    return g_test_run();
}
