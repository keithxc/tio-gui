/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

static const char matrix_w15_serial[] =
    "\r\n[W15] ERROR addr=0x2a timeout=400 ms\r\n"
    "[W15] WARNING retry=2\r\n"
    "[W15] READY state=OK\r\n"
    "[W15] W15_WATCHDOG semantic-complete\r\n";

static guint matrix_w15_occurrences(const char *text, const char *needle)
{
    guint count = 0;
    for (const char *p = text; p && (p = strstr(p, needle)); p += strlen(needle)) ++count;
    return count;
}

static guint matrix_w15_received_lines(GtkTextView *view)
{
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(view);
    GtkTextIter a, b; gtk_text_buffer_get_bounds(buffer, &a, &b);
    g_autofree char *text = gtk_text_buffer_get_text(buffer, &a, &b, FALSE);
    return matrix_w15_occurrences(text, "semantic-complete");
}

static void matrix_w15_receive_text(int master, guint64 *rx, GtkTextView *view)
{
    guint64 expected = *rx + strlen(matrix_w15_serial);
    guint previous = matrix_w15_received_lines(view);
    matrix_write(master, matrix_w15_serial);
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while ((*rx < expected || matrix_w15_received_lines(view) <= previous) &&
           g_get_monotonic_time() < deadline) matrix_spin(5);
    g_assert_cmpuint(*rx, ==, expected);
    g_assert_cmpuint(matrix_w15_received_lines(view), ==, previous + 1);
    /* The reused workspace may still be inspecting earlier analyzer telemetry.
     * Inspect and photograph the fresh RX as a user returning to live output. */
    GtkTextIter end; gtk_text_buffer_get_end_iter(gtk_text_view_get_buffer(view), &end);
    gtk_text_view_scroll_to_iter(view, &end, 0, TRUE, 0, 1);
    matrix_spin(20);
}

static void matrix_w15_semantic_spans(GtkTextView *view, const char *custom, gboolean builtins)
{
    matrix_w15_span(view, "ERROR", "rule:errors");
    matrix_w15_span(view, "WARN", "rule:warnings");
    matrix_w15_span(view, "READY", "rule:ready");
    matrix_w15_span(view, "W15_WATCHDOG", custom);
    /* Native CRT overlays only configured rules, preserving libvterm ANSI
     * spans. Built-in token rules belong to the separate semantic log view. */
    if (builtins) {
        matrix_w15_span(view, "0x2a", "hex");
        matrix_w15_span(view, "400 ms", "duration");
    }
    /* The shipping phosphor console remains charcoal in both application
     * themes. Its receive spans therefore use the dark-surface palette;
     * editor chips independently follow the surrounding Light/Dark chrome. */
    const char *names[] = {"rule:errors", "rule:warnings", "rule:ready", custom};
    const char *swatches[] = {"error", "warning", "ok", "boot"};
    for (guint i = 0; i < G_N_ELEMENTS(names); ++i) {
        GtkTextTag *tag = gtk_text_tag_table_lookup(
            gtk_text_buffer_get_tag_table(gtk_text_view_get_buffer(view)), names[i]);
        GdkRGBA expected, *actual = NULL;
        g_assert_true(gdk_rgba_parse(&expected, tio_highlight_swatch_color(swatches[i], TRUE)));
        g_object_get(tag, "foreground-rgba", &actual, NULL);
        g_assert_nonnull(actual);
        if (!gdk_rgba_equal(&expected, actual)) {
            g_autofree char *wanted = gdk_rgba_to_string(&expected), *observed = gdk_rgba_to_string(actual);
            g_error("W15 CRT tag '%s' color %s != charcoal-surface color %s", names[i], observed, wanted);
        }
        gdk_rgba_free(actual);
    }
}
