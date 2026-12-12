/* SPDX-License-Identifier: GPL-3.0-only */
#include "highlighter.h"
#include <string.h>
static void drain(void)
{
    guint guard = 0;
    while (g_main_context_pending(NULL) && guard++ < 10000) g_main_context_iteration(NULL, FALSE);
    g_assert_cmpuint(guard, <, 10000);
}
static gboolean tagged(GtkTextBuffer *buffer, gint offset, const char *name)
{
    GtkTextTag *tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buffer), name);
    GtkTextIter iter; gtk_text_buffer_get_iter_at_offset(buffer, &iter, offset);
    return tag && gtk_text_iter_has_tag(&iter, tag);
}
static void literal_case_offsets(void)
{
    g_autoptr(GtkTextBuffer) buffer = gtk_text_buffer_new(NULL);
    TioHighlighter *h = tio_highlighter_new(buffer);
    const char *ini = "[rule:literal]\npattern=a.b\nmode=literal\nswatch=error\ninsensitive=false\n";
    g_assert_true(tio_highlighter_rules(h, ini, NULL));
    const char *text = "中 a.b A.B axb\n";
    tio_highlighter_feed(h, (const guint8 *)text, strlen(text)); tio_highlighter_flush(h); drain();
    g_assert_true(tagged(buffer, 2, "rule:literal"));
    g_assert_false(tagged(buffer, 6, "rule:literal"));
    g_assert_false(tagged(buffer, 10, "rule:literal"));
    GtkTextIter a, b; gtk_text_buffer_get_bounds(buffer, &a, &b);
    g_autofree char *after = gtk_text_buffer_get_text(buffer, &a, &b, TRUE);
    g_assert_cmpstr(after, ==, text);
    g_assert_cmpint(gtk_text_buffer_get_char_count(buffer), ==, g_utf8_strlen(text, -1));
    tio_highlighter_free(h);
}
static void safe_and_legacy(void)
{
    g_assert_true(tio_highlight_rules_validate(tio_highlight_rule_presets(), NULL));
    const char *good[] = {"ERROR|FAULT|PANIC", "[A-Z]{1,12}:[0-9]+", "BOOT (ready|done)", "a\\+b"};
    const char *bad[] = {"(a+)+$", "(a|aa)*!", "(?=ERROR)", "a{2,}", "a{1,999}", "a++", "(a)\\1"};
    for (guint i = 0; i < G_N_ELEMENTS(good); ++i) {
        g_autoptr(GKeyFile) file = g_key_file_new();
        g_key_file_set_string(file, "rule:test", "pattern", good[i]);
        g_key_file_set_string(file, "rule:test", "mode", "ere");
        g_key_file_set_string(file, "rule:test", "swatch", "info");
        g_autofree char *ini = g_key_file_to_data(file, NULL, NULL);
        g_assert_true(tio_highlight_rules_validate(ini, NULL));
    }
    for (guint i = 0; i < G_N_ELEMENTS(bad); ++i) {
        g_autoptr(GKeyFile) file = g_key_file_new();
        g_key_file_set_string(file, "rule:test", "pattern", bad[i]);
        g_key_file_set_string(file, "rule:test", "mode", "ere");
        g_key_file_set_string(file, "rule:test", "swatch", "info");
        g_autofree char *ini = g_key_file_to_data(file, NULL, NULL);
        g_assert_false(tio_highlight_rules_validate(ini, NULL));
    }
    /* Missing mode/case/swatch keeps the original profile interpretation. */
    g_assert_true(tio_highlight_rules_validate("[rule:old]\npattern=(a+)+$\ncolor=red\nbold=true\n", NULL));
    g_assert_false(tio_highlight_rules_validate("[rule:x]\npattern=x\ncolor=red\n[rule:x]\npattern=y\ncolor=blue\n", NULL));
    g_assert_false(tio_highlight_rules_validate("[rule:x]\npattern=x\nmode=literal\nswatch=unknown\n", NULL));
    g_assert_false(tio_highlight_rules_validate("[rule:x]\npattern=x\nmode=literal\nswatch=ok\ninsensitive=maybe\n", NULL));
}
static void atomic_reapply_search_mirror(void)
{
    g_autoptr(GtkTextBuffer) buffer = gtk_text_buffer_new(NULL), mirror_buffer = gtk_text_buffer_new(NULL);
    TioHighlighter *h = tio_highlighter_new(buffer), *mirror = tio_highlighter_new(mirror_buffer);
    tio_highlighter_mirror(h, mirror);
    gtk_text_buffer_set_text(buffer, "中 watchdog WATCHDOG\n", -1);
    gtk_text_buffer_set_text(mirror_buffer, "中 watchdog WATCHDOG\n", -1);
    GtkTextIter a, b; gtk_text_buffer_get_iter_at_offset(buffer, &a, 2); gtk_text_buffer_get_iter_at_offset(buffer, &b, 10);
    GtkTextTag *search = gtk_text_buffer_create_tag(buffer, "tio-search-match", "background", "yellow", "foreground", "black", NULL);
    gtk_text_buffer_apply_tag(buffer, search, &a, &b);
    GtkTextMark *mark = gtk_text_buffer_create_mark(buffer, "stable-search", &a, TRUE);
    const char *ini = "[rule:dog]\npattern=WATCHDOG\nmode=literal\ninsensitive=true\nswatch=warning\n";
    g_assert_true(tio_highlighter_rules(h, ini, NULL)); drain();
    g_assert_true(tagged(buffer, 2, "rule:dog")); g_assert_true(tagged(buffer, 11, "rule:dog"));
    g_assert_true(tagged(mirror_buffer, 2, "rule:dog"));
    g_assert_true(tagged(buffer, 2, "tio-search-match"));
    GtkTextTag *keyword = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buffer), "rule:dog");
    g_assert_cmpint(gtk_text_tag_get_priority(search), >, gtk_text_tag_get_priority(keyword));
    gtk_text_buffer_get_iter_at_mark(buffer, &a, mark); g_assert_cmpint(gtk_text_iter_get_offset(&a), ==, 2);
    g_assert_false(tio_highlighter_rules(h, "[rule:bad]\npattern=(\ncolor=red\n", NULL));
    g_assert_true(tagged(buffer, 2, "rule:dog"));
    g_assert_true(tio_highlighter_rules(h, "", NULL)); drain();
    g_assert_false(tagged(buffer, 2, "rule:dog")); g_assert_false(tagged(mirror_buffer, 2, "rule:dog"));
    g_assert_true(tagged(buffer, 2, "tio-search-match"));
    tio_highlighter_free(h); tio_highlighter_free(mirror); drain();
}
static void ere_leftmost_longest(void)
{
    g_autoptr(GtkTextBuffer) buffer = gtk_text_buffer_new(NULL);
    TioHighlighter *h = tio_highlighter_new(buffer);
    const char *ini = "[rule:longest]\npattern=A|AB\nmode=ere\nswatch=info\ninsensitive=false\n";
    g_assert_true(tio_highlighter_rules(h, ini, NULL));
    const char *text = "中 AB A AB!\n";
    tio_highlighter_feed(h, (const guint8 *)text, strlen(text)); tio_highlighter_flush(h); drain();
    g_assert_true(tagged(buffer, 2, "rule:longest")); g_assert_true(tagged(buffer, 3, "rule:longest"));
    g_assert_false(tagged(buffer, 4, "rule:longest")); g_assert_true(tagged(buffer, 5, "rule:longest"));
    g_assert_true(tagged(buffer, 7, "rule:longest")); g_assert_true(tagged(buffer, 8, "rule:longest"));
    g_assert_false(tagged(buffer, 9, "rule:longest"));
    /* Empty alternatives must advance one full UTF-8 character and still find
     * later nonempty matches, without moving or rewriting the buffer. */
    g_assert_true(tio_highlighter_rules(h, "[rule:empty]\npattern=Z*|AB\nmode=ere\nswatch=ok\n", NULL)); drain();
    g_assert_true(tagged(buffer, 2, "rule:empty")); g_assert_true(tagged(buffer, 3, "rule:empty"));
    g_assert_true(tagged(buffer, 7, "rule:empty")); g_assert_true(tagged(buffer, 8, "rule:empty"));
    g_assert_false(tagged(buffer, 0, "rule:empty"));
    /* Missing mode remains legacy first-alternative behavior. */
    g_assert_true(tio_highlighter_rules(h, "[rule:legacy]\npattern=A|AB\ncolor=red\n", NULL)); drain();
    g_assert_true(tagged(buffer, 2, "rule:legacy")); g_assert_false(tagged(buffer, 3, "rule:legacy"));
    GtkTextIter a, b; gtk_text_buffer_get_bounds(buffer, &a, &b);
    g_autofree gchar *actual = gtk_text_buffer_get_text(buffer, &a, &b, TRUE); g_assert_cmpstr(actual, ==, text);
    tio_highlighter_free(h); drain();
}
static void bounds_and_work(void)
{
    g_autoptr(GString) ini = g_string_new(NULL);
    for (guint i = 0; i < 32; ++i) g_string_append_printf(ini, "[rule:%u]\npattern=a+a+a+a+a+a+a+b\nmode=ere\nswatch=error\n", i);
    g_assert_true(tio_highlight_rules_validate(ini->str, NULL));
    g_autoptr(GtkTextBuffer) buffer = gtk_text_buffer_new(NULL); TioHighlighter *h = tio_highlighter_new(buffer);
    g_assert_true(tio_highlighter_rules(h, ini->str, NULL));
    g_autofree char *line = g_strnfill(16384, 'a');
    gint64 before = g_get_monotonic_time();
    tio_highlighter_feed(h, (const guint8 *)line, strlen(line)); tio_highlighter_flush(h); drain();
    g_assert_cmpint(g_get_monotonic_time() - before, <, 1000000);
    g_string_append(ini, "[rule:33]\npattern=x\nmode=literal\nswatch=ok\n");
    g_assert_false(tio_highlight_rules_validate(ini->str, NULL));
    g_autofree char *large = g_strnfill(1025, 'a');
    g_autofree char *oversize = g_strdup_printf("[rule:long]\npattern=%s\nmode=literal\nswatch=ok\n", large);
    g_assert_false(tio_highlight_rules_validate(oversize, NULL));
    tio_highlighter_free(h); drain();
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/w15/highlight/literal-case-offsets", literal_case_offsets);
    g_test_add_func("/w15/highlight/safe-ere-legacy", safe_and_legacy);
    g_test_add_func("/w15/highlight/reapply-search-mirror", atomic_reapply_search_mirror);
    g_test_add_func("/w15/highlight/ere-leftmost-longest", ere_leftmost_longest);
    g_test_add_func("/w15/highlight/bounds-work", bounds_and_work);
    return g_test_run();
}
