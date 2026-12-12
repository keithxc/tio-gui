/* SPDX-License-Identifier: GPL-3.0-only */
#define _POSIX_C_SOURCE 200809L
#include "ui_language.h"
#include <glib/gstdio.h>
#include <fcntl.h>
#include <locale.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void append_word(GByteArray *bytes, guint32 value)
{
    value = GUINT32_TO_LE(value);
    g_byte_array_append(bytes, (const guint8 *)&value, 4);
}

/* A real external MO override, including a two-form plural, exercises the
 * configurable directory without depending on installed OS locales. */
static void write_catalog(const char *path)
{
    const char metadata[] = "Content-Type: text/plain; charset=UTF-8\nPlural-Forms: nplurals=2; plural=(n != 1);\n";
    const char plural_id[] = "Found %u serial device\0Found %u serial devices";
    const char plural_value[] = "one %u port\0many %u ports";
    const char *ids[] = {"", "Connect", plural_id};
    const char *values[] = {metadata, "External Connect", plural_value};
    const guint32 ilens[] = {0, 7, sizeof plural_id - 1};
    const guint32 vlens[] = {sizeof metadata - 1, 16, sizeof plural_value - 1};
    g_autoptr(GByteArray) bytes = g_byte_array_new();
    append_word(bytes, 0x950412de); append_word(bytes, 0); append_word(bytes, 3);
    append_word(bytes, 28); append_word(bytes, 52); append_word(bytes, 0); append_word(bytes, 0);
    guint32 offset = 76;
    for (guint i = 0; i < 3; i++) { append_word(bytes, ilens[i]); append_word(bytes, offset); offset += ilens[i] + 1; }
    for (guint i = 0; i < 3; i++) { append_word(bytes, vlens[i]); append_word(bytes, offset); offset += vlens[i] + 1; }
    for (guint i = 0; i < 3; i++) g_byte_array_append(bytes, (const guint8 *)ids[i], ilens[i] + 1);
    for (guint i = 0; i < 3; i++) g_byte_array_append(bytes, (const guint8 *)values[i], vlens[i] + 1);
    g_assert_true(g_file_set_contents(path, (const char *)bytes->data, bytes->len, NULL));
}

static gint stop_reading;
static gpointer translate_worker(gpointer unused)
{
    (void)unused;
    while (!g_atomic_int_get(&stop_reading)) {
        const char *text = ui_translate("Connect");
        const char *valid[] = {"Connect", "External Connect", "连接", "連線", "接続", "연결"};
        gboolean found = FALSE;
        for (guint i = 0; i < G_N_ELEMENTS(valid); i++) found |= !strcmp(text, valid[i]);
        g_assert_true(found);
        g_assert_nonnull(ui_ntranslate("Found %u serial device", "Found %u serial devices", 2));
    }
    return NULL;
}

/* Fresh processes exercise GLib's cached system-locale discovery independently
 * from the catalog switching and malformed override fixtures in the parent. */
static void check_system_cases(const char *program)
{
    const char *cases[][2] = {
        {"ko", "연결"}, {"ko_KR.UTF-8", "연결"}, {"ko-KR", "연결"}, {"KO_kr", "연결"},
        {"fr_FR:ko_KR", "연결"}, {"ko_KR:de", "연결"}, {"en_US:ko_KR", "Connect"},
        {"de_DE.UTF-8", "Verbinden"}, {"ja_JP.UTF-8", "接続"},
        {"zh_CN.UTF-8", "连接"}, {"zh_HK.UTF-8", "連線"},
        {"fr_FR", "Connect"}, {"C", "Connect"}, {"POSIX", "Connect"},
    };
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
        gchar *args[] = {(gchar *)program, "--system-case", (gchar *)cases[i][0], (gchar *)cases[i][1], NULL};
        g_autofree gchar *output = NULL, *error = NULL;
        gint status = 0;
        g_assert_true(g_spawn_sync(NULL, args, NULL, 0, NULL, NULL, &output, &error, &status, NULL));
        if (!g_spawn_check_wait_status(status, NULL))
            g_error("System locale %s failed: %s%s", cases[i][0], output, error);
    }
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "--system-case")) {
        g_setenv("LANGUAGE", argv[2], TRUE);
        ui_language_init(NULL);
        g_assert_true(ui_language_select("system"));
        g_assert_cmpstr(ui_translate("Connect"), ==, argv[3]);
        return 0;
    }
    g_test_init(&argc, &argv, NULL);
    check_system_cases(argv[0]);
    /* Set the fixture before initialization or worker creation; language
     * selection must preserve it, including the development override. */
    g_setenv("LANGUAGE", "de", TRUE);
    g_setenv("TIO_GUI_LANGUAGE", "en", TRUE);
    g_autofree gchar *locale = g_strdup(setlocale(LC_ALL, NULL));
    g_autofree gchar *lang = g_strdup(g_getenv("LANG"));
    g_autofree gchar *lc_all = g_strdup(g_getenv("LC_ALL"));
    g_autofree gchar *directory = g_dir_make_tmp("tio-ui-language-XXXXXX", NULL);
    g_assert_nonnull(directory);
    g_autofree gchar *parent = g_build_filename(directory, "de", NULL);
    g_autofree gchar *messages = g_build_filename(directory, "de", "LC_MESSAGES", NULL);
    g_assert_cmpint(g_mkdir(parent, 0700), ==, 0);
    g_assert_cmpint(g_mkdir(messages, 0700), ==, 0);
    g_autofree gchar *path = g_build_filename(messages, "tio-gui.mo", NULL);
    write_catalog(path);
    /* Special/oversized configured catalogs must fall back to the embedded
     * translation without blocking on a FIFO or allocating the oversized file. */
    const char *rejected_languages[] = {"ja", "zh_TW"};
    for (guint i = 0; i < G_N_ELEMENTS(rejected_languages); i++) {
        g_autofree gchar *base = g_build_filename(directory, rejected_languages[i], NULL);
        g_autofree gchar *folder = g_build_filename(base, "LC_MESSAGES", NULL);
        g_autofree gchar *file = g_build_filename(folder, "tio-gui.mo", NULL);
        g_assert_cmpint(g_mkdir(base, 0700), ==, 0); g_assert_cmpint(g_mkdir(folder, 0700), ==, 0);
        if (!i) g_assert_cmpint(mkfifo(file, 0600), ==, 0);
        else {
            int fd = g_open(file, O_WRONLY | O_CREAT | O_EXCL, 0600); g_assert_cmpint(fd, >=, 0);
            g_assert_cmpint(ftruncate(fd, 16 * 1024 * 1024 + 1), ==, 0); close(fd);
        }
    }
    ui_language_init(directory);
    g_assert_true(ui_language_select("system"));
    g_assert_cmpstr(ui_translate("Connect"), ==, "External Connect");
    g_assert_cmpstr(ui_ntranslate("Found %u serial device", "Found %u serial devices", 1), ==, "one %u port");
    g_assert_cmpstr(ui_ntranslate("Found %u serial device", "Found %u serial devices", 3), ==, "many %u ports");
    const char *retained = ui_translate("Connect");
    g_assert_true(ui_language_select("zh_CN"));
    g_assert_cmpstr(ui_translate("Connect"), ==, "连接");
    g_assert_cmpstr(retained, ==, "External Connect");
    g_assert_false(ui_language_select("unavailable"));
    g_assert_cmpstr(ui_translate("Connect"), ==, "连接");
    g_assert_cmpstr(ui_translate("untranslated sentinel"), ==, "untranslated sentinel");
    for (guint i = 0; i < G_N_ELEMENTS(rejected_languages); i++) {
        g_assert_true(ui_language_select(rejected_languages[i]));
        g_assert_cmpstr(ui_translate("Connect"), !=, "Connect");
        g_autofree gchar *base = g_build_filename(directory, rejected_languages[i], NULL);
        g_autofree gchar *folder = g_build_filename(base, "LC_MESSAGES", NULL);
        g_autofree gchar *file = g_build_filename(folder, "tio-gui.mo", NULL);
        g_assert_cmpint(g_remove(file), ==, 0); g_assert_cmpint(g_rmdir(folder), ==, 0); g_assert_cmpint(g_rmdir(base), ==, 0);
    }
    const char *matrix[][2] = {
        {"en", "Connect"}, {"zh_CN", "连接"}, {"zh_TW", "連線"},
        {"ja", "接続"}, {"de", "External Connect"}, {"ko", "연결"},
    };
    for (guint i = 0; i < G_N_ELEMENTS(matrix); i++) {
        g_assert_true(ui_language_select(matrix[i][0]));
        g_assert_cmpstr(ui_translate("Connect"), ==, matrix[i][1]);
    }
    g_assert_true(ui_language_select("ko"));
    g_assert_cmpstr(ui_translate("Check Now"), ==, "지금 확인");
    const gulong counts[] = {0, 1, 2, 100, G_MAXULONG};
    for (guint i = 0; i < G_N_ELEMENTS(counts); i++)
        g_assert_cmpstr(ui_ntranslate("Found %u serial device", "Found %u serial devices", counts[i]),
                       ==, "직렬 장치 %u개를 찾았습니다");
    /* Only canonical persisted IDs are accepted; failed selection preserves Korean. */
    g_assert_false(ui_language_select("ko_KR"));
    g_assert_false(ui_language_select("ko-KR"));
    g_assert_cmpstr(ui_translate("Connect"), ==, "연결");
    GThread *worker = g_thread_new("translate", translate_worker, NULL);
    for (guint i = 0; i < 6000; i++)
        g_assert_true(ui_language_select(matrix[i % G_N_ELEMENTS(matrix)][0]));
    g_atomic_int_set(&stop_reading, TRUE); g_thread_join(worker);
    g_assert_true(ui_language_select("en"));
    g_assert_cmpstr(ui_translate("Connect"), ==, "Connect");
    g_assert_cmpstr(ui_ntranslate("one", "many", 2), ==, "many");
    g_assert_cmpstr(g_getenv("LANGUAGE"), ==, "de");
    g_assert_cmpstr(g_getenv("TIO_GUI_LANGUAGE"), ==, "en");
    g_assert_cmpstr(g_getenv("LANG"), ==, lang);
    g_assert_cmpstr(g_getenv("LC_ALL"), ==, lc_all);
    g_assert_cmpstr(setlocale(LC_ALL, NULL), ==, locale);
    g_assert_cmpint(g_remove(path), ==, 0); g_assert_cmpint(g_rmdir(messages), ==, 0);
    g_assert_cmpint(g_rmdir(parent), ==, 0); g_assert_cmpint(g_rmdir(directory), ==, 0);
    return 0;
}
