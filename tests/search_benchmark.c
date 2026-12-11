/* SPDX-License-Identifier: GPL-3.0-only */
/* See run_search_benchmark.py. Build this same driver against each revision. */
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include "console_search.h"
#include "highlighter.h"

enum { CAPACITY = 10000, BURSTS = 8, LINES_PER_BURST = 5 };
typedef struct {
    const char *name, *pattern, *marker;
    guint period;
    gboolean sensitive, regex;
} Query;

/* Distinct fixed queries per tab. The last one exercises general PCRE2. */
static const Query queries[] = {
    {"literal", "ALARM", "ALARM", 41, TRUE, FALSE},
    {"caseless", "warning", "WaRnInG", 67, FALSE, FALSE},
    {"regex", "FAULT-[0-9]{2}", "FAULT-17", 97, TRUE, TRUE},
};
typedef struct {
    GtkTextView *view;
    GtkLabel *label;
    GtkWidget *entry;
    GtkTextBuffer *buffer;
    TioHighlighter *highlighter;
    const Query *query;
    guint next_line, evicted;
} Tab;

static double cpu_ms(void)
{
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
    return 1000.0 * (r.ru_utime.tv_sec + r.ru_stime.tv_sec) +
           (r.ru_utime.tv_usec + r.ru_stime.tv_usec) / 1000.0;
}

static void pump_until(gint64 deadline)
{
    do {
        for (guint i = 0; i < 32 && g_main_context_iteration(NULL, FALSE); ++i) {}
        if (g_get_monotonic_time() >= deadline) break;
        g_usleep(500);
    } while (TRUE);
}

static void count_evictions(GtkTextBuffer *buffer, GtkTextIter *start,
                            GtkTextIter *end, gpointer data)
{
    (void)buffer;
    if (gtk_text_iter_get_offset(start) == 0)
        ((Tab *)data)->evicted += gtk_text_iter_get_line(end);
}

static void feed(Tab *tab, guint count)
{
    GString *block = g_string_sized_new(count * 80);
    for (guint i = 0; i < count; ++i) {
        guint id = tab->next_line++;
        const char *marker = id % tab->query->period == 0 ? tab->query->marker : "normal";
        g_string_append_printf(block, "%08u 測溫 %-8s sample from board temperature sensor\n", id, marker);
    }
    tio_highlighter_feed(tab->highlighter, (const guint8 *)block->str, block->len);
    g_string_free(block, TRUE);
}

/* Independent ground truth from the injected line numbers. Walk all GTK tag
 * boundaries, including any extra tags outside the expected spans. */
static void check_matches(Tab *tab)
{
    GtkTextTag *tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(tab->buffer),
                                                "tio-search-match");
    g_assert_nonnull(tag);
    gint lines = gtk_text_buffer_get_line_count(tab->buffer) - 1;
    g_assert_cmpint(lines, ==, CAPACITY - 1);
    guint first = tab->next_line - (guint)lines;
    g_assert_cmpuint(first, ==, tab->evicted);
    GtkTextIter it;
    gtk_text_buffer_get_start_iter(tab->buffer, &it);
    g_assert_false(gtk_text_iter_has_tag(&it, tag));
    guint matches = 0, index = 0, reported = 0;
    for (guint id = first; id < tab->next_line; ++id) {
        if (id % tab->query->period != 0) continue;
        g_assert_true(gtk_text_iter_forward_to_tag_toggle(&it, tag));
        g_assert_cmpint(gtk_text_iter_get_line(&it), ==, (gint)(id - first));
        g_assert_cmpint(gtk_text_iter_get_line_offset(&it), ==, 12);
        g_assert_true(gtk_text_iter_forward_to_tag_toggle(&it, tag));
        g_assert_cmpint(gtk_text_iter_get_line(&it), ==, (gint)(id - first));
        g_assert_cmpint(gtk_text_iter_get_line_offset(&it), ==, 12 + (gint)strlen(tab->query->marker));
        ++matches;
    }
    g_assert_false(gtk_text_iter_forward_to_tag_toggle(&it, tag));
    g_assert_cmpint(sscanf(gtk_label_get_text(tab->label), "%u / %u", &index, &reported), ==, 2);
    g_assert_cmpuint(reported, ==, matches);
}

static void measure(Tab *tab, TioSearchMode mode)
{
    const Query *q = tab->query;
    double cpu = cpu_ms();
    gint64 start = g_get_monotonic_time();
    gboolean ok = tio_console_search(tab->view, q->pattern, q->sensitive, q->regex,
                                     TRUE, mode, tab->label, tab->entry);
    double wall = (g_get_monotonic_time() - start) / 1000.0;
    const char *phase = mode == TIO_SEARCH_FIRST ? "first" :
                        mode == TIO_SEARCH_NEXT ? "next" : "refresh";
    g_print("search %s %s %.3f %.3f\n", phase, q->name, wall, cpu_ms() - cpu);
    if (!ok) g_error("%s %s: %s", phase, q->name, gtk_label_get_text(tab->label));
}

typedef struct { gint64 queued, dispatched; } Probe;
static gboolean dispatch_input(gpointer data)
{
    ((Probe *)data)->dispatched = g_get_monotonic_time();
    return G_SOURCE_REMOVE;
}
static gboolean scroll_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    (void)widget; (void)clock;
    ((Probe *)data)->dispatched = g_get_monotonic_time();
    return G_SOURCE_REMOVE;
}

int main(int argc, char **argv)
{
    int rounds = argc == 2 ? atoi(argv[1]) : 12;
    if (rounds < 1 || rounds > 1000 || !gtk_init_check()) return 2;
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    GtkNotebook *book = GTK_NOTEBOOK(gtk_notebook_new());
    Tab tabs[G_N_ELEMENTS(queries)] = {0};
    gtk_window_set_child(window, GTK_WIDGET(book));
    gtk_window_set_default_size(window, 900, 600);
    for (guint i = 0; i < G_N_ELEMENTS(tabs); ++i) {
        Tab *t = &tabs[i];
        t->query = &queries[i];
        t->label = GTK_LABEL(g_object_ref_sink(gtk_label_new("")));
        t->entry = g_object_ref_sink(gtk_entry_new());
        t->view = GTK_TEXT_VIEW(gtk_text_view_new());
        t->buffer = gtk_text_view_get_buffer(t->view);
        t->highlighter = tio_highlighter_new(t->buffer);
        g_signal_connect(t->buffer, "delete-range", G_CALLBACK(count_evictions), t);
        GtkWidget *scroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(t->view));
        gtk_notebook_append_page(book, scroll, gtk_label_new(t->query->name));
        feed(t, CAPACITY);
    }
    gtk_window_present(window);
    pump_until(g_get_monotonic_time() + 200000);
    for (guint i = 0; i < G_N_ELEMENTS(tabs); ++i) {
        measure(&tabs[i], TIO_SEARCH_FIRST);
        check_matches(&tabs[i]);
    }
    double streaming_cpu = cpu_ms();
    gint64 streaming_start = g_get_monotonic_time();
    for (int round = 0; round < rounds; ++round) {
        guint active = round % G_N_ELEMENTS(tabs);
        gtk_notebook_set_current_page(book, (gint)active);
        gint64 start = g_get_monotonic_time();
        for (int burst = 0; burst < BURSTS; ++burst) {
            pump_until(start + (burst + 1) * 30000);
            for (guint i = 0; i < G_N_ELEMENTS(tabs); ++i)
                feed(&tabs[i], LINES_PER_BURST);
        }
        pump_until(start + 250000);
        Probe input = {.queued = g_get_monotonic_time()};
        g_idle_add(dispatch_input, &input);
        for (guint i = 0; i < G_N_ELEMENTS(tabs); ++i)
            measure(&tabs[i], TIO_SEARCH_REFRESH);
        while (!input.dispatched) g_main_context_iteration(NULL, TRUE);
        g_print("input %.3f\n", (input.dispatched - input.queued) / 1000.0);

        GtkTextView *view = tabs[active].view;
        GtkAdjustment *adj = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(view));
        Probe scroll = {.queued = g_get_monotonic_time()};
        gtk_widget_add_tick_callback(GTK_WIDGET(view), scroll_tick, &scroll, NULL);
        gtk_adjustment_set_value(adj, (round / G_N_ELEMENTS(tabs)) % 2
            ? 0 : gtk_adjustment_get_upper(adj) - gtk_adjustment_get_page_size(adj));
        while (!scroll.dispatched) g_main_context_iteration(NULL, TRUE);
        g_print("scroll %.3f\n", (scroll.dispatched - scroll.queued) / 1000.0);

        for (guint i = 0; i < G_N_ELEMENTS(tabs); ++i) {
            Tab *t = &tabs[i];
            check_matches(t);
            measure(t, TIO_SEARCH_NEXT);
            check_matches(t);
        }
    }
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#ifdef __APPLE__
    double peak_mib = r.ru_maxrss / (1024.0 * 1024.0);
#else
    double peak_mib = r.ru_maxrss / 1024.0;
#endif
    g_print("summary %d %u %u %.3f\n", rounds, tabs[0].evicted,
            gtk_text_buffer_get_char_count(tabs[0].buffer), peak_mib);
    g_print("stream %.3f %.3f\n", (g_get_monotonic_time() - streaming_start) / 1000.0,
            cpu_ms() - streaming_cpu);
    for (guint i = 0; i < G_N_ELEMENTS(tabs); ++i) {
        tio_highlighter_free(tabs[i].highlighter);
        g_object_unref(tabs[i].label);
        g_object_unref(tabs[i].entry);
    }
    gtk_window_destroy(window);
    return 0;
}
