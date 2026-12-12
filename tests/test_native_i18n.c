/* SPDX-License-Identifier: GPL-3.0-only */
/* Link with native_i18n.c and a header embedding zh_CN, zh_TW, ja, de and ko. */
#include "native_i18n.h"
#include <string.h>

int main(void)
{
    g_assert_cmpstr(native_translate("Device"), ==, "设备");
    g_assert_true(native_set_language("zh_CN"));
    g_assert_cmpstr(native_translate("Device"), ==, "设备");
    g_assert_true(native_set_language("zh_TW"));
    g_assert_cmpstr(native_translate("Device"), ==, "裝置");
    g_assert_cmpstr(native_translate("Session"), ==, "工作階段");
    g_assert_cmpstr(native_translate("Profiles"), ==, "設定檔");
    g_assert_cmpstr(native_translate("missing catalog key"), ==, "missing catalog key");
    g_assert_null(native_translate(NULL));
    g_assert_cmpstr(native_ptranslate("unused-context", "Device"), ==, "Device");
    g_assert_cmpstr(native_ntranslate("Found %u serial device", "Found %u serial devices", 2),
                    ==, "發現 %u 個序列埠裝置");
    g_assert_true(native_set_language("ja"));
    g_assert_cmpstr(native_translate("Device"), ==, "デバイス");
    g_assert_true(native_set_language("ko"));
    g_assert_cmpstr(native_translate("Device"), ==, "장치");
    g_assert_cmpstr(native_translate("Language"), ==, "언어");
    g_assert_cmpstr(native_translate("Check Now"), ==, "지금 확인");
    const gulong korean_counts[] = {0, 1, 2, 100, G_MAXULONG};
    for (guint i = 0; i < G_N_ELEMENTS(korean_counts); i++)
        g_assert_cmpstr(native_ntranslate("Found %u serial device", "Found %u serial devices", korean_counts[i]),
                       ==, "직렬 장치 %u개를 찾았습니다");
    g_assert_true(native_set_language("de"));
    g_assert_cmpstr(native_ntranslate("Found %u serial device", "Found %u serial devices", 1),
                    !=, native_ntranslate("Found %u serial device", "Found %u serial devices", 2));
    g_assert_true(native_set_language("en"));
    g_assert_cmpstr(native_translate("Device"), ==, "Device");
    g_assert_cmpstr(native_ntranslate("one", "many", 0), ==, "many");
    g_assert_false(native_set_language("unknown"));
    g_assert_cmpstr(native_translate("Device"), ==, "Device");
    g_assert_false(native_set_language(NULL));
    /* The persisted order keeps English at index 1; unsupported old system
     * preferences migrate to Chinese without dropping any new choice. */
    const char *expected[] = {"zh_CN", "en", "zh_TW", "ja", "de", "ko"};
    const char *const *names = native_language_names();
    for (guint i = 0; i < G_N_ELEMENTS(expected); i++) {
        g_assert_cmpstr(native_language_id(i), ==, expected[i]);
        g_assert_cmpuint(native_language_index(expected[i]), ==, i);
        g_assert_cmpstr(native_language_normalize(expected[i]), ==, expected[i]);
        g_assert_nonnull(names[i]);
        if (!strcmp(expected[i], "ko")) g_assert_cmpstr(names[i], ==, "한국어");
    }
    g_assert_null(names[G_N_ELEMENTS(expected)]);
    g_assert_null(native_language_id(G_MAXUINT));
    g_assert_cmpstr(native_language_normalize(NULL), ==, "zh_CN");
    g_assert_cmpstr(native_language_normalize("system"), ==, "zh_CN");
    g_assert_cmpstr(native_language_normalize("invalid"), ==, "zh_CN");

    /* A widget retains its English source ID through arbitrary switches. */
    const char *id = NULL;
    g_autofree char *text = g_strdup("设备");
    for (guint pass = 0; pass < 2; pass++) {
        for (guint i = 0; i < G_N_ELEMENTS(expected); i++) {
            g_assert_true(native_set_language(expected[i]));
            char *next = g_strdup(native_retranslate(&id, text));
            g_assert_cmpstr(id, ==, "Device");
            g_assert_cmpstr(next, ==, native_translate("Device"));
            g_free(text); text = next;
        }
    }
    g_assert_true(native_set_language("en"));
    id = NULL;
    g_assert_cmpstr(native_retranslate(&id, "장치"), ==, "Device");
    g_assert_cmpstr(id, ==, "Device");
    /* Dynamic text invalidates a stale property ID. User entries/payloads are
     * never passed to this API by either native widget walker. */
    g_assert_cmpstr(native_retranslate(&id, "custom payload 123"), ==, "custom payload 123");
    g_assert_null(id);
    g_assert_null(native_retranslate(&id, NULL));
    g_assert_cmpstr(native_retranslate(NULL, "Device"), ==, "Device");
    g_assert_true(native_set_language("en"));
    g_assert_cmpstr(native_retranslate(&id, "裝置"), ==, "Device");
    g_assert_cmpstr(id, ==, "Device");
    g_assert_cmpstr(native_retranslate(&id, "工作階段"), ==, "Session");
    g_assert_cmpstr(id, ==, "Session");
    return 0;
}
