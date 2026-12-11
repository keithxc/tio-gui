/* SPDX-License-Identifier: GPL-3.0-only */
#include <glib.h>
#include <glib/gstdio.h>
#include "settings.h"
#include "quick_groups.h"
#include "quick_presets.h"
#include "payload.h"
#include <string.h>

static void mutation(void)
{
    g_autoptr(GPtrArray) groups = tio_quick_groups_new();
    TioQuickGroup *g = tio_quick_group_add(groups, "设备控制", NULL);
    g_assert_nonnull(g);
    for (guint i = 0; i < 24; ++i) {
        g_autofree gchar *label = g_strdup_printf("Command %u", i);
        TioQuickCommand c = {label, "AT\\r", 0, 0, 0, i, i % 6, 0};
        g_assert_true(tio_quick_command_set(g, i, &c, NULL));
    }
    g_assert_cmpuint(g->commands->len, ==, 24);
    g_assert_true(tio_quick_group_rename(groups, 0, "Renamed", NULL));
    g_assert_null(tio_quick_group_add(groups, "Renamed", NULL));
    g_assert_nonnull(tio_quick_group_add(groups, "Other", NULL));
    g_assert_false(tio_quick_group_rename(groups, 1, "Renamed", NULL));
    g_autofree gchar *json = tio_quick_groups_encode(groups, NULL);
    g_assert_nonnull(json);
    GPtrArray *decoded = NULL;
    g_assert_true(tio_quick_groups_decode(&decoded, json, strlen(json), NULL));
    g_autofree gchar *again = tio_quick_groups_encode(decoded, NULL);
    g_assert_cmpstr(json, ==, again);
    TioQuickCommand bad = {"bad", "GG", 1, 0, 0, 0, 0, 0};
    g_assert_false(tio_quick_command_set(g, 0, &bad, NULL));
    g_assert_cmpstr(((TioQuickCommand *)g->commands->pdata[0])->payload, ==, "AT\\r");
    g_ptr_array_remove_index(g->commands, 0);
    g_assert_cmpuint(g->commands->len, ==, 23);
    g_assert_cmpuint(((TioQuickGroup *)decoded->pdata[0])->commands->len, ==, 24);
    g_ptr_array_unref(decoded);
}
static void crc_roundtrip(void)
{
    g_autoptr(GPtrArray) groups = tio_quick_groups_new();
    GString *name = g_string_new("Default ");
    for (guint i = 0; i < 150; ++i) g_string_append(name, "串口🚀");
    TioQuickGroup *g = tio_quick_group_add(groups, name->str, NULL);
    g_assert_nonnull(g);
    /* Every payload CRC ID is accepted through all three command modes,
     * survives JSON export/import and produces the exact payload bytes. */
    for (guint mode = 0; mode < 3; ++mode)
        for (guint crc = 0; crc < 6; ++crc) {
            TioQuickCommand c = {name->str, mode == 1 ? "31 32 33 34 35 36 37 38 39" : "123456789", mode, 3, crc, 0, 0, 0};
            g_assert_true(tio_quick_command_set(g, g->commands->len, &c, NULL));
        }
    g_autofree gchar *json = tio_quick_groups_encode(groups, NULL);
    GPtrArray *parsed = NULL;
    g_assert_nonnull(json);
    g_assert_true(tio_quick_groups_decode(&parsed, json, strlen(json), NULL));
    TioQuickGroup *round = parsed->pdata[0];
    g_assert_cmpstr(round->name, ==, name->str);
    for (guint i = 0; i < round->commands->len; ++i) {
        TioQuickCommand *c = round->commands->pdata[i];
        g_assert_cmpstr(c->label, ==, name->str);
        g_assert_cmpuint(c->crc, ==, i % 6);
        g_assert_true(tio_quick_command_valid(c, NULL));
        g_autoptr(GByteArray) actual = c->mode == 2 ? tio_payload_build_literal(c->payload, c->ending, c->crc, NULL)
            : tio_payload_build(c->payload, c->mode == 1, c->ending, c->crc, NULL);
        const guint8 checksums[][4] = {{0}, {0xf4}, {0x37, 0x4b}, {0x26, 0x39, 0xf4, 0xcb}, {0xdd}, {0x31}};
        const guint sizes[] = {0, 1, 2, 4, 1, 1};
        guint8 expected[15] = "123456789";
        memcpy(expected + 9, checksums[c->crc], sizes[c->crc]);
        expected[9 + sizes[c->crc]] = '\r'; expected[10 + sizes[c->crc]] = '\n';
        g_assert_cmpmem(actual->data, actual->len, expected, 11 + sizes[c->crc]);
    }
    TioQuickCommand bad = {"Invalid CRC", "AB", 0, 0, 6, 0, 0, 0};
    g_assert_false(tio_quick_command_set(g, 0, &bad, NULL));
    g_ptr_array_unref(parsed); g_string_free(name, TRUE);
}
static void invalid_json(void)
{
    GPtrArray *groups = tio_quick_groups_new();
    tio_quick_group_add(groups, "Original", NULL);
    GPtrArray *original = groups;
    const char *bad[] = {
        "", "null", "[]", "{\"version\":1,\"groups\":[],}",
        "{\"version\":01,\"groups\":[]}", "{\"version\":1.0,\"groups\":[]}",
        "{\"version\":1,\"version\":1,\"groups\":[]}",
        "{\"version\":1,\"ver\\u0073ion\":1,\"groups\":[]}",
        "{\"version\":1,\"groups\":[{\"name\":\"x\",\"na\\u006de\":\"y\",\"commands\":[]}]}",
        "{\"version\":1,\"groups\":[],\"unknown\":1}",
        "{\"version\":1,\"groups\":[{\"name\":\"x\\u0000\",\"commands\":[]}]}",
        "{\"version\":1,\"groups\":[{\"name\":\"\\ud800\",\"commands\":[]}]}",
        "{\"version\":1,\"groups\":[]} extra",
        "{\"version\":1,\"groups\":[{\"name\":\"x\",\"commands\":[]},{\"name\":\"x\",\"commands\":[]}]}",
        "{\"version\":1,\"groups\":[{\"name\":\"x\",\"commands\":[{\"label\":\"x\",\"payload\":\"GG\",\"mode\":1,\"ending\":0,\"crc\":0,\"delay\":0}]}]}"
    };
    for (guint i = 0; i < G_N_ELEMENTS(bad); ++i) {
        g_autoptr(GError) error = NULL;
        g_assert_false(tio_quick_groups_decode(&groups, bad[i], strlen(bad[i]), &error));
        g_assert_nonnull(error); g_assert_true(groups == original);
    }
    const char *good = "{\"groups\":[{\"commands\":[],\"name\":\"\\ud83d\\ude80\"}],\"version\":1}";
    g_assert_true(tio_quick_groups_decode(&groups, good, strlen(good), NULL));
    g_assert_cmpstr(((TioQuickGroup *)groups->pdata[0])->name, ==, "🚀");
    g_ptr_array_unref(groups);
}
static void persisted(void)
{
    const char *root = g_getenv("TIO_GROUPS_TEST_DIR");
    if (!root) { g_test_skip("Set TIO_GROUPS_TEST_DIR to private resolved test directory"); return; }
    g_autofree gchar *dir = g_build_filename(root, "groups-XXXXXX", NULL);
    g_assert_nonnull(g_mkdtemp(dir));
    g_autofree gchar *path = g_build_filename(dir, "settings.ini", NULL);
    g_autofree gchar *backup = g_strconcat(path, ".bk", NULL);
    TioSettings s, loaded; tio_settings_init(&s); tio_settings_init(&loaded);
    /* Actual legacy session file is parsed through the production loader. */
    g_assert_true(g_file_set_contents(path, "[session]\nlabel-1=Legacy\npayload-1=AT\\\\r\nquick-delay-1=25\n", -1, NULL));
    g_assert_true(tio_settings_load_from_file(&s, path, NULL));
    g_assert_null(s.defaults.quick_groups);
    GPtrArray *groups = tio_quick_groups_ensure(&s.defaults);
    TioQuickGroup *g = groups->pdata[0];
    g_assert_cmpstr(((TioQuickCommand *)g->commands->pdata[0])->label, ==, "Legacy");
    g_assert_cmpuint(((TioQuickCommand *)g->commands->pdata[0])->delay, ==, 25);
    TioQuickCommand extra = {"Fifth", "01 02", 1, 3, 2, 60000, 5, 0};
    g_assert_true(tio_quick_command_set(g, 4, &extra, NULL));
    g_assert_cmpstr(g->name, ==, "Default");
    s.crt_mouse = TRUE;
    tio_settings_store_profile(&s, "Bench", &s.defaults); tio_settings_add_tab(&s, &s.defaults);
    g_assert_true(tio_settings_save_to_store(&s, path, NULL));
    g_assert_true(tio_settings_load_from_store(&loaded, path, NULL));
    g_assert_true(loaded.crt_mouse);
    g_assert_cmpuint(((TioQuickCommand *)((TioQuickGroup *)loaded.defaults.quick_groups->pdata[0])->commands->pdata[4])->color, ==, 5);
    g_assert_cmpuint(((TioQuickGroup *)loaded.defaults.quick_groups->pdata[0])->commands->len, ==, 5);
    g_assert_cmpuint(((TioQuickGroup *)tio_settings_find_profile(&loaded, "Bench")->session.quick_groups->pdata[0])->commands->len, ==, 5);
    g_assert_nonnull(((TioSessionConfig *)loaded.tab_configs->pdata[0])->quick_groups);
    TioQuickGroup *profile_group = tio_settings_find_profile(&loaded, "Bench")->session.quick_groups->pdata[0];
    g_assert_cmpuint(((TioQuickCommand *)profile_group->commands->pdata[4])->color, ==, 5);
    /* Deep copies remain independent, including intentional empty collections. */
    g_ptr_array_set_size(s.defaults.quick_groups, 0);
    g_assert_cmpuint(((TioQuickGroup *)tio_settings_find_profile(&s, "Bench")->session.quick_groups->pdata[0])->commands->len, ==, 5);
    g_assert_true(tio_settings_save_to_store(&s, path, NULL));
    tio_settings_clear(&loaded); tio_settings_init(&loaded);
    g_assert_true(tio_settings_load_from_store(&loaded, path, NULL));
    g_assert_cmpuint(tio_quick_groups_ensure(&loaded.defaults)->len, ==, 0);
    /* A malformed new JSON field cannot replace the current loaded settings. */
    g_assert_true(g_file_set_contents(path, "[defaults]\ncommand-groups=invalid\n", -1, NULL));
    g_assert_false(tio_settings_load_from_file(&loaded, path, NULL));
    g_assert_true(loaded.crt_mouse);
    TioSettings recovered; tio_settings_init(&recovered);
    g_assert_true(tio_settings_load_from_store(&recovered, path, NULL));
    g_assert_cmpuint(((TioQuickGroup *)recovered.defaults.quick_groups->pdata[0])->commands->len, ==, 5);
    tio_settings_clear(&recovered);
    tio_settings_clear(&loaded); tio_settings_clear(&s);
    g_unlink(path); g_unlink(backup); g_rmdir(dir);
}
static void failed_save_and_copy(void)
{
    const char *root = g_getenv("TIO_GROUPS_TEST_DIR");
    if (!root) { g_test_skip("Set TIO_GROUPS_TEST_DIR"); return; }
    g_autofree gchar *path = g_build_filename(root, "groups-failure.ini", NULL);
    g_autofree gchar *backup = g_strconcat(path, ".bk", NULL);
    TioSettings s; tio_settings_init(&s);
    TioQuickGroup *g = tio_quick_groups_ensure(&s.defaults)->pdata[0];
    g_assert_true(tio_settings_save_to_store(&s, path, NULL));
    g_autofree gchar *before = NULL; gsize length;
    g_assert_true(g_file_get_contents(path, &before, &length, NULL));
    TioQuickCommand *c = g->commands->pdata[0];
    g_free(c->payload); c->payload = g_strdup("GG"); c->mode = 1;
    g_assert_null(tio_quick_groups_encode(s.defaults.quick_groups, NULL));
    tio_settings_store_profile(&s, "Invalid snapshot", &s.defaults);
    TioQuickGroup *copy = tio_settings_find_profile(&s, "Invalid snapshot")->session.quick_groups->pdata[0];
    g_assert_cmpuint(copy->commands->len, ==, 4);
    g_assert_cmpstr(((TioQuickCommand *)copy->commands->pdata[0])->payload, ==, "GG");
    g_autoptr(GError) error = NULL;
    g_assert_false(tio_settings_save_to_store(&s, path, &error)); g_assert_nonnull(error);
    g_autofree gchar *after = NULL;
    g_assert_true(g_file_get_contents(path, &after, NULL, NULL)); g_assert_cmpstr(before, ==, after);
    /* The invalid profile remains invalid even after fixing the original. */
    g_free(c->payload); c->payload = g_strdup("01");
    g_assert_false(tio_settings_save_to_store(&s, path, NULL));
    /* Bounds reject before constructing a multi-megabyte escaped envelope. */
    g_free(c->payload); c->payload = g_strnfill(TIO_QUICK_JSON_MAX, '\n'); c->mode = 2;
    g_assert_null(tio_quick_groups_encode(s.defaults.quick_groups, NULL));
    g_assert_cmpstr(((TioQuickCommand *)copy->commands->pdata[0])->payload, ==, "GG");
    tio_settings_clear(&s); g_unlink(path); g_unlink(backup);
}
static void invalid_legacy(void)
{
    TioSessionConfig s, copy; tio_session_config_init(&s); tio_session_config_init(&copy);
    g_free(s.quick_payloads[1]); s.quick_payloads[1] = g_strdup("GG"); s.quick_modes[1] = 1;
    TioQuickGroup *g = tio_quick_groups_ensure(&s)->pdata[0];
    g_assert_cmpstr(g->name, ==, "Default"); g_assert_cmpuint(g->commands->len, ==, 4);
    TioQuickCommand *bad = g->commands->pdata[1]; g_assert_cmpstr(bad->payload, ==, "GG");
    g_assert_true(bad->legacy); g_assert_false(tio_quick_command_valid(bad, NULL));
    tio_session_config_copy(&copy, &s);
    g_autofree gchar *json = tio_quick_groups_encode(copy.quick_groups, NULL); g_assert_nonnull(json);
    GPtrArray *parsed = NULL;
    g_assert_true(tio_quick_groups_decode(&parsed, json, strlen(json), NULL));
    TioQuickGroup *round = parsed->pdata[0]; g_assert_cmpuint(round->commands->len, ==, 4);
    g_assert_cmpstr(((TioQuickCommand *)round->commands->pdata[1])->payload, ==, "GG");
    TioQuickCommand repaired = {"Enter", "0A", 1, 0, 0, 0, 2, 0};
    g_assert_true(tio_quick_command_set(g, 1, &repaired, NULL));
    g_assert_cmpstr(((TioQuickCommand *)((TioQuickGroup *)copy.quick_groups->pdata[0])->commands->pdata[1])->payload, ==, "GG");
    g_ptr_array_unref(parsed); tio_session_config_clear(&s); tio_session_config_clear(&copy);
}
static void legacy_compatibility(void)
{
    TioSessionConfig s, copy; tio_session_config_init(&s); tio_session_config_init(&copy);
    gsize length;
    g_autofree gchar *ini = tio_quick_presets_encode(&s, &length);
    g_assert_true(tio_quick_presets_decode(&copy, ini, length, NULL));
    for (guint i = 0; i < TIO_GUI_QUICK_BUTTON_COUNT; ++i)
        g_assert_cmpstr(s.quick_payloads[i], ==, copy.quick_payloads[i]);
    g_assert_null(copy.quick_groups);
    tio_session_config_clear(&s); tio_session_config_clear(&copy);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/w6/groups/mutation-json", mutation);
    g_test_add_func("/w6/groups/all-crcs-long-utf8-roundtrip", crc_roundtrip);
    g_test_add_func("/w6/groups/strict-json", invalid_json);
    g_test_add_func("/w6/groups/persisted-migration", persisted);
    g_test_add_func("/w6/groups/legacy-four-slots", legacy_compatibility);
    g_test_add_func("/w6/groups/save-failure-copy-limits", failed_save_and_copy);
    g_test_add_func("/w6/groups/invalid-legacy-retained", invalid_legacy);
    return g_test_run();
}
