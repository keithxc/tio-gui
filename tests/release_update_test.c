/* SPDX-License-Identifier: GPL-3.0-only */
#include "release_update.h"
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <string.h>

static gchar *fixture(const gchar *tag, const gchar *url, const gchar *body)
{
    g_autoptr(JsonBuilder) b = json_builder_new();
    json_builder_begin_object(b);
    const gchar *keys[] = {"tag_name", "html_url", "body", "name", "published_at"};
    const gchar *values[] = {tag, url, body, "Release", "2026-12-12T00:00:00Z"};
    for (guint i = 0; i < G_N_ELEMENTS(keys); ++i) {
        json_builder_set_member_name(b, keys[i]);
        if (values[i]) json_builder_add_string_value(b, values[i]); else json_builder_add_null_value(b);
    }
    json_builder_set_member_name(b, "draft"); json_builder_add_boolean_value(b, FALSE);
    json_builder_set_member_name(b, "prerelease"); json_builder_add_boolean_value(b, FALSE);
    json_builder_end_object(b);
    g_autoptr(JsonNode) root = json_builder_get_root(b);
    g_autoptr(JsonGenerator) g = json_generator_new(); json_generator_set_root(g, root);
    return json_generator_to_data(g, NULL);
}

static void parse_body(TioRelease *release, const gchar *body)
{
    g_autofree gchar *json = fixture("v1.10.2", TIO_RELEASE_TAG_PREFIX "v1.10.2", body);
    g_autoptr(GError) error = NULL;
    g_assert_true(tio_release_parse(json, -1, release, &error)); g_assert_no_error(error);
}

static void test_versions(void)
{
    TioRelease release = {0}; parse_body(&release, NULL);
    const gchar *older[] = {"1.9.99", "v1.10.1", "1.0.9999", "0.100.100", "1.10.1-dev.92+git"};
    for (guint i = 0; i < G_N_ELEMENTS(older); ++i) g_assert_true(tio_release_newer(&release, older[i]));
    const gchar *others[] = {"1.10.2", "1.10.2-dev", "v1.10.2+build", "1.10.3", "2.0.0", "invalid", "1.10", "1.10.2-", "1.10.2 ", NULL};
    for (guint i = 0; i < G_N_ELEMENTS(others); ++i) g_assert_false(tio_release_newer(&release, others[i]));
    tio_release_clear(&release);
    const gchar *bad_tags[] = {"v1.2", "1.2.3.4", "1.2.3-rc.1", "1.2.3+git", "V1.2.3", " 1.2.3", "1.2.3\n", "-1.2.3", "1.a.3", "", NULL};
    for (guint i = 0; i < G_N_ELEMENTS(bad_tags); ++i) {
        g_autofree gchar *json = fixture(bad_tags[i], NULL, NULL);
        g_autoptr(GError) error = NULL;
        g_assert_false(tio_release_parse(json, -1, &release, &error)); g_assert_nonnull(error); g_assert_null(release.tag);
    }
    g_autofree gchar *json = fixture("v999999999999999999999999.2.3", NULL, NULL);
    g_assert_true(tio_release_parse(json, -1, &release, NULL));
    g_assert_true(tio_release_newer(&release, "999999999999999999999998.999.999"));
    g_assert_false(tio_release_newer(&release, "999999999999999999999999.2.3-dev"));
    tio_release_clear(&release);
}

static void test_json_types(void)
{
    const gchar *invalid[] = {"null", "[]", "{}", "{", "{} trailing",
        "{\"tag_name\":\"1.2.3\",\"draft\":false}",
        "{\"tag_name\":\"1.2.3\",\"draft\":0,\"prerelease\":false}",
        "{\"tag_name\":\"1.2.3\",\"draft\":\"false\",\"prerelease\":false}",
        "{\"tag_name\":\"1.2.3\",\"draft\":false,\"prerelease\":null}",
        "{\"tag_name\":\"1.2.3\",\"draft\":true,\"prerelease\":false}",
        "{\"tag_name\":\"1.2.3\",\"draft\":false,\"prerelease\":true}",
        "{\"tag_name\":123,\"draft\":false,\"prerelease\":false}"};
    TioRelease release = {0}; parse_body(&release, "Keep me");
    for (guint i = 0; i < G_N_ELEMENTS(invalid); ++i) {
        g_autoptr(GError) error = NULL;
        g_assert_false(tio_release_parse(invalid[i], -1, &release, &error));
        g_assert_nonnull(error); g_assert_cmpstr(release.tag, ==, "v1.10.2");
    }
    gchar bad_utf8[] = {'{', (gchar)0xff, '}', 0};
    g_assert_false(tio_release_parse(bad_utf8, 3, &release, NULL));
    const gchar embedded[] = "{}\0garbage";
    g_assert_false(tio_release_parse(embedded, sizeof embedded - 1, &release, NULL));
    g_autofree gchar *huge = g_malloc0(1024 * 1024 + 2); memset(huge, ' ', 1024 * 1024 + 1);
    g_assert_false(tio_release_parse(huge, -1, &release, NULL));
    g_assert_false(tio_release_parse(NULL, -1, &release, NULL));
    g_assert_false(tio_release_parse("{}", -2, &release, NULL));
    tio_release_clear(&release);
}

static void test_urls(void)
{
    const gchar *urls[] = {NULL, "http://github.com/keithxc/tio-gui/releases/tag/v1.10.2",
        "https://github.com/keithxc/tio-gui/releases/tag/v1.10.1",
        "https://github.com/keithxc/tio-gui/releases/tag/v1.10.2?x=1",
        "https://github.com/keithxc/tio-gui/releases/tag/v1.10.2#x",
        "https://github.com/keithxc/tio-gui/releases/tag/v1.10.2/",
        "https://github.com.evil/keithxc/tio-gui/releases/tag/v1.10.2",
        "https://github.com@evil/keithxc/tio-gui/releases/tag/v1.10.2",
        "https://github.com/keithxc/tio-gui/releases/tag/%761.10.2",
        "javascript:alert(1)", "file:///etc/passwd", " " TIO_RELEASE_TAG_PREFIX "v1.10.2",
        TIO_RELEASE_TAG_PREFIX "v1.10.2\r\nX: bad"};
    for (guint i = 0; i < G_N_ELEMENTS(urls); ++i) {
        g_autofree gchar *json = fixture("v1.10.2", urls[i], NULL);
        TioRelease release = {0}; g_assert_true(tio_release_parse(json, -1, &release, NULL));
        g_assert_cmpstr(release.url, ==, TIO_RELEASE_LATEST);
        g_assert_cmpstr(tio_release_safe_url(&release), ==, TIO_RELEASE_LATEST); tio_release_clear(&release);
    }
    TioRelease release = {0}; parse_body(&release, NULL);
    g_assert_cmpstr(tio_release_safe_url(&release), ==, TIO_RELEASE_TAG_PREFIX "v1.10.2");
    g_free(release.url); release.url = g_strdup("https://evil.test");
    g_assert_cmpstr(tio_release_safe_url(&release), ==, TIO_RELEASE_LATEST);
    tio_release_clear(&release); g_assert_cmpstr(tio_release_safe_url(NULL), ==, TIO_RELEASE_LATEST);
}

static void test_metadata(void)
{
    TioRelease r = {0};
    parse_body(&r, "<!-- tio-gui-update\nlevel: critical\nnotice: Safe  and\tstable.\nnotice.en: English\nnotice.zh-CN: 简体\nnotice.zh-TW: 繁體\nnotice.ja: 日本語\nnotice.ko: 한국어\nnotice.de: Deutsch\nnotice.fr: Ignored\n-->\n# Changes\n- **Faster** [serial](https://example.com) with `fixes`.");
    g_assert_cmpint(r.level, ==, TIO_RELEASE_CRITICAL);
    const gchar *locales[] = {"en_US.UTF-8", "zh_CN", "zh-Hans", "zh_TW.UTF-8", "zh-Hant", "ja_JP", "ko-KR", "de_DE@euro", "fr_FR"};
    const gchar *expected[] = {"English", "简体", "简体", "繁體", "繁體", "日本語", "한국어", "Deutsch", "Safe and stable."};
    for (guint i = 0; i < G_N_ELEMENTS(locales); ++i) g_assert_cmpstr(tio_release_notice(&r, locales[i]), ==, expected[i]);
    g_assert_cmpuint(g_hash_table_size(r.notices), ==, 6);
    g_assert_cmpstr(r.summary, ==, "Faster serial with fixes.");
    parse_body(&r, "<!-- tio-gui-update: level=recommended; notice=Please update; notice-zh-TW=請更新 -->\nSummary");
    g_assert_cmpint(r.level, ==, TIO_RELEASE_RECOMMENDED); g_assert_cmpstr(tio_release_notice(&r, "zh_TW"), ==, "請更新");
    parse_body(&r, "<!-- tio-gui-update-level: critical --><!-- tio-gui-update-notice: Urgent -->\n<!-- tio-gui-update-notice-zh-CN: 请更新 -->");
    g_assert_cmpint(r.level, ==, TIO_RELEASE_CRITICAL); g_assert_cmpstr(tio_release_notice(&r, "zh_CN"), ==, "请更新");
    g_assert_cmpstr(tio_release_notice(&r, NULL), ==, "Urgent");
    parse_body(&r, "<!-- tio-gui-update\nnotice.en: English fallback\nnotice.fr: Unsupported\n-->\nSummary");
    g_assert_cmpstr(tio_release_notice(&r, "fr"), ==, "English fallback");
    parse_body(&r, "# Title\n```\nuntrusted code\n```\n![Image](http://example.com)\n> A **tidy** summary.\n<!-- hidden -->");
    g_assert_cmpstr(tio_release_notice(&r, "en"), ==, "A tidy summary.");
    parse_body(&r, "<!-- tio-gui-update-impostor: level=critical -->\nVisible\n<!-- unfinished metadata");
    g_assert_cmpint(r.level, ==, TIO_RELEASE_OPTIONAL); g_assert_cmpstr(tio_release_notice(&r, "en"), ==, "Visible");
    parse_body(&r, "115200 baud is now supported.");
    g_assert_cmpstr(r.summary, ==, "115200 baud is now supported.");
    parse_body(&r, "1. Numbered summary");
    g_assert_cmpstr(r.summary, ==, "Numbered summary");
    parse_body(&r, "<!-- tio-gui-update\nnotice: First; second; third.\n-->");
    g_assert_cmpstr(tio_release_notice(&r, "en"), ==, "First; second; third.");
    g_autofree gchar *long_line = g_strnfill(900000, '[');
    parse_body(&r, long_line);
    g_assert_cmpuint(strlen(r.summary), <=, 1600);
    tio_release_clear(&r);
}

static void test_ignore(void)
{
    TioUpdateCache cache; tio_update_cache_init(&cache);
    g_assert_false(tio_update_ignore(&cache)); parse_body(&cache.release, "Optional");
    g_assert_true(tio_update_ignore(&cache)); g_assert_true(tio_update_ignored(&cache));
    tio_update_restore(&cache); g_assert_false(tio_update_ignored(&cache));
    g_assert_true(tio_update_ignore(&cache));
    parse_body(&cache.release, "<!-- tio-gui-update-level: critical -->");
    g_assert_false(tio_update_ignored(&cache)); g_assert_false(tio_update_ignore(&cache));
    parse_body(&cache.release, "<!-- tio-gui-update-level: recommended -->");
    g_assert_true(tio_update_ignored(&cache));
    g_free(cache.release.tag); cache.release.tag = g_strdup("v1.10.3"); g_assert_false(tio_update_ignored(&cache));
    tio_update_cache_clear(&cache);
}

static void test_cache(void)
{
    g_autofree gchar *dir = g_dir_make_tmp("tio-gui-update-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_autofree gchar *settings = g_build_filename(dir, "serial.ini", NULL);
    g_assert_true(g_file_set_contents(settings, "serial sentinel", -1, NULL));
    TioUpdateCache cache; tio_update_cache_init(&cache); tio_update_cache_set_settings_path(&cache, settings);
    g_autofree gchar *path = tio_update_cache_path(&cache);
    g_assert_cmpstr(path, !=, settings); g_assert_true(g_str_has_suffix(path, G_DIR_SEPARATOR_S "update-cache.json"));
    tio_update_cache_load(&cache); g_assert_true(cache.auto_check_updates); g_assert_null(cache.release.tag);
    parse_body(&cache.release, "<!-- tio-gui-update: level=recommended; notice=Update -->");
    cache.etag = g_strdup("W/\"12345\""); cache.last_check_unix = 1797000000; cache.auto_check_updates = FALSE;
    g_assert_true(tio_update_ignore(&cache)); g_assert_true(tio_update_cache_save(&cache, NULL));
    tio_update_cache_load(&cache);
    g_assert_cmpstr(cache.release.tag, ==, "v1.10.2"); g_assert_cmpstr(cache.etag, ==, "W/\"12345\"");
    g_assert_cmpint(cache.release.level, ==, TIO_RELEASE_RECOMMENDED); g_assert_cmpstr(tio_release_notice(&cache.release, "en"), ==, "Update");
    g_assert_true(tio_update_ignored(&cache)); g_assert_false(cache.auto_check_updates); g_assert_cmpint(cache.last_check_unix, ==, 1797000000);
    g_autofree gchar *serial = NULL; g_assert_true(g_file_get_contents(settings, &serial, NULL, NULL)); g_assert_cmpstr(serial, ==, "serial sentinel");
    parse_body(&cache.release, "<!-- tio-gui-update-level: critical -->");
    g_free(cache.etag); cache.etag = g_strdup("\"abc\"\r\nInjected: bad");
    g_assert_true(tio_update_cache_save(&cache, NULL)); tio_update_cache_load(&cache);
    g_assert_null(cache.etag); g_assert_null(cache.ignored_tag); g_assert_false(tio_update_ignore(&cache));
    const gchar *corrupt[] = {"{", "[]", "{}", "{\"schema_version\":2,\"auto_check_updates\":false,\"last_check_unix\":3}",
        "{\"schema_version\":1,\"auto_check_updates\":0,\"last_check_unix\":3}",
        "{\"schema_version\":1,\"auto_check_updates\":false,\"last_check_unix\":-1}",
        "{\"schema_version\":1,\"auto_check_updates\":false,\"last_check_unix\":1,\"release\":{}}"};
    for (guint i = 0; i < G_N_ELEMENTS(corrupt); ++i) {
        g_assert_true(g_file_set_contents(path, corrupt[i], -1, NULL)); tio_update_cache_load(&cache);
        g_assert_true(cache.auto_check_updates); g_assert_null(cache.release.tag); g_assert_null(cache.etag);
        g_assert_cmpint(cache.last_check_unix, ==, 0); g_assert_cmpstr(cache.settings_path, ==, settings);
    }
    g_assert_true(g_file_set_contents(path, "{\"schema_version\":1,\"auto_check_updates\":false,\"last_check_unix\":4,\"release\":null,\"etag\":[1],\"ignored_tag\":4}", -1, NULL));
    tio_update_cache_load(&cache); g_assert_false(cache.auto_check_updates); g_assert_null(cache.etag); g_assert_null(cache.ignored_tag);
    g_autofree gchar *oversize = g_strnfill(2 * 1024 * 1024 + 1, ' ');
    g_assert_true(g_file_set_contents(path, oversize, -1, NULL)); tio_update_cache_load(&cache);
    g_assert_true(cache.auto_check_updates); g_assert_null(cache.release.tag);
    const gchar nul_cache[] = "{}\0untrusted";
    g_assert_true(g_file_set_contents(path, nul_cache, sizeof nul_cache - 1, NULL)); tio_update_cache_load(&cache);
    g_assert_true(cache.auto_check_updates);
    cache.last_check_unix = -1; g_autoptr(GError) error = NULL; g_assert_false(tio_update_cache_save(&cache, &error)); g_assert_nonnull(error);
    tio_update_cache_clear(&cache); g_remove(path); g_remove(settings); g_rmdir(dir);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/release/versions", test_versions);
    g_test_add_func("/release/json-types", test_json_types);
    g_test_add_func("/release/urls", test_urls);
    g_test_add_func("/release/metadata", test_metadata);
    g_test_add_func("/release/ignore", test_ignore);
    g_test_add_func("/release/cache", test_cache);
    return g_test_run();
}
