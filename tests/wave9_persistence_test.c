/* SPDX-License-Identifier: GPL-3.0-only */
#include "settings.h"
#include "quick_groups.h"
#include "quick_presets.h"
#include <glib/gstdio.h>
#include <string.h>

static GPtrArray *fixture(void)
{
    GPtrArray *groups = tio_quick_groups_new();
    for (guint i = 0; i < 7; i++) {
        g_autofree char *name = g_strdup_printf("组 %u 😀 \\\"", i);
        TioQuickGroup *g = tio_quick_group_add(groups, name, NULL); g_assert_nonnull(g);
        for (guint j = 0; j < 18; j++) {
            g_autofree char *label = g_strdup_printf("%u:%u\t引号\"", i, j);
            TioQuickCommand c = {label, j % 3 == 1 ? "00 FF 31 32" : "AT\\r\\x00",
                j % 3, j % 4, j % 6, j * 31, j % 6, 0};
            g_assert_true(tio_quick_command_set(g, j, &c, NULL));
        }
    }
    return groups;
}
static void equal(const GPtrArray *a, const GPtrArray *b)
{
    g_assert_nonnull(b); g_assert_cmpuint(a->len, ==, b->len);
    for (guint i = 0; i < a->len; i++) {
        TioQuickGroup *x = a->pdata[i], *y = b->pdata[i];
        g_assert_cmpstr(x->name, ==, y->name); g_assert_cmpuint(x->commands->len, ==, y->commands->len);
        for (guint j = 0; j < x->commands->len; j++) {
            TioQuickCommand *c = x->commands->pdata[j], *d = y->commands->pdata[j];
            g_assert_cmpstr(c->label, ==, d->label); g_assert_cmpstr(c->payload, ==, d->payload);
            g_assert_cmpuint(c->mode, ==, d->mode); g_assert_cmpuint(c->ending, ==, d->ending);
            g_assert_cmpuint(c->crc, ==, d->crc); g_assert_cmpuint(c->delay, ==, d->delay);
            g_assert_cmpuint(c->color, ==, d->color); g_assert_cmpuint(c->legacy, ==, d->legacy);
        }
    }
}
static void check_settings(const TioSettings *s, const GPtrArray *groups)
{
    equal(groups, s->defaults.quick_groups);
    TioProfile *profile = tio_settings_find_profile(s, "Bench"); g_assert_nonnull(profile);
    equal(groups, profile->session.quick_groups);
    /* Portable export intentionally omits session tabs. */
    for (guint i = 0; i < s->tab_configs->len; i++)
        equal(groups, ((TioSessionConfig *)s->tab_configs->pdata[i])->quick_groups);
}
static void persistence(void)
{
    const char *root = g_getenv("TIO_WAVE9_WORK"); g_assert_nonnull(root);
    g_assert_cmpint(g_mkdir_with_parents(root, 0700), ==, 0);
    g_autofree char *dir = g_build_filename(root, "groups-XXXXXX", NULL);
    g_assert_nonnull(g_mkdtemp(dir));
    g_autofree char *path = g_build_filename(dir, "settings.ini", NULL);
    g_autofree char *backup = g_strconcat(path, ".bk", NULL);
    g_autofree char *json_path = g_build_filename(dir, "groups.json", NULL);
    TioSettings s, read; tio_settings_init(&s); tio_settings_init(&read);
    s.defaults.quick_groups = fixture();
    tio_settings_store_profile(&s, "Bench", &s.defaults); tio_settings_add_tab(&s, &s.defaults);
    /* Actual on-disk standalone JSON export/import. */
    g_autofree char *json = tio_quick_groups_encode(s.defaults.quick_groups, NULL);
    g_assert_true(g_file_set_contents(json_path, json, -1, NULL));
    g_autofree char *disk = NULL; gsize size;
    g_assert_true(g_file_get_contents(json_path, &disk, &size, NULL));
    GPtrArray *parsed = NULL; g_assert_true(tio_quick_groups_decode(&parsed, disk, size, NULL));
    equal(s.defaults.quick_groups, parsed);
    /* All JSON prefixes except the complete envelope must fail atomically. */
    for (gsize n = 0; n < size - 1; n++) {
        GPtrArray *old = parsed;
        g_assert_false(tio_quick_groups_decode(&parsed, disk, n, NULL));
        g_assert_true(parsed == old);
    }
    const char *malformed[] = {"null", "[]", "{\"version\":2,\"groups\":[]}",
        "{\"version\":1,\"groups\":[],\"groups\":[]}",
        "{\"version\":1,\"groups\":[{\"name\":\"x\",\"commands\":[{}]}]}",
        "{\"version\":1,\"groups\":[{\"name\":\"x\\u0000\",\"commands\":[]}]}"};
    for (guint i = 0; i < G_N_ELEMENTS(malformed); i++) {
        GPtrArray *old = parsed;
        g_assert_false(tio_quick_groups_decode(&parsed, malformed[i], strlen(malformed[i]), NULL));
        g_assert_true(old == parsed); equal(s.defaults.quick_groups, parsed);
    }
    equal(s.defaults.quick_groups, parsed); g_ptr_array_unref(parsed);
    /* Single-file INI, portable INI, alternating checksummed INI store. */
    for (guint format = 0; format < 3; format++) {
        gboolean ok = format == 0 ? tio_settings_save_to_file(&s, path, NULL) :
            format == 1 ? tio_settings_export_portable(&s, path, NULL) :
            tio_settings_save_to_store(&s, path, NULL);
        g_assert_true(ok);
        g_assert_true(format == 2 ? tio_settings_load_from_store(&read, path, NULL) :
            tio_settings_load_from_file(&read, path, NULL));
        check_settings(&read, s.defaults.quick_groups);
        if (format != 1) g_assert_cmpuint(read.tab_configs->len, ==, 1);
        tio_settings_clear(&read); tio_settings_init(&read);
        g_unlink(path); g_unlink(backup);
    }
    g_assert_true(tio_settings_save_to_store(&s, path, NULL));
    g_assert_true(tio_settings_save_to_store(&s, path, NULL));
    g_assert_true(g_file_set_contents(path, "[defaults]\ncommand-groups={broken\n", -1, NULL));
    g_assert_true(tio_settings_load_from_store(&read, path, NULL));
    check_settings(&read, s.defaults.quick_groups);
    g_assert_false(tio_settings_load_from_file(&read, path, NULL));
    check_settings(&read, s.defaults.quick_groups);
    g_assert_true(g_file_set_contents(backup, "[broken", -1, NULL));
    g_assert_false(tio_settings_load_from_store(&read, path, NULL));
    check_settings(&read, s.defaults.quick_groups);
    /* Both malformed slots require explicit reset; save preserves evidence. */
    g_assert_false(tio_settings_save_to_store(&s, path, NULL));
    g_unlink(path); g_unlink(backup);
    g_assert_true(tio_settings_save_to_store(&s, path, NULL));
    g_assert_true(tio_settings_load_from_store(&read, path, NULL));
    check_settings(&read, s.defaults.quick_groups);
    tio_settings_clear(&read); tio_settings_clear(&s);
    g_autofree char *lock_path = g_strconcat(path, ".lock", NULL);
    g_unlink(json_path); g_unlink(path); g_unlink(backup); g_unlink(lock_path);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}
static void legacy_ini(void)
{
    /* Legacy INI supports exactly four slots, modes 0/1, CRC IDs 0..3.
     * It cannot represent multigroups: exercise migration via the real API. */
    TioSessionConfig a, b; tio_session_config_init(&a); tio_session_config_init(&b);
    for (guint i = 0; i < 4; i++) {
        g_free(a.quick_payloads[i]); a.quick_payloads[i] = g_strdup(i % 2 ? "00 FF 31" : "AT\\r");
        a.quick_modes[i] = i % 2; a.quick_crcs[i] = i; a.quick_endings[i] = i; a.quick_delays[i] = i * 100;
    }
    gsize size; g_autofree char *ini = tio_quick_presets_encode(&a, &size);
    const char *root = g_getenv("TIO_WAVE9_WORK"); g_assert_nonnull(root);
    g_assert_cmpint(g_mkdir_with_parents(root, 0700), ==, 0);
    g_autofree char *dir = g_build_filename(root, "legacy-XXXXXX", NULL);
    g_assert_nonnull(g_mkdtemp(dir));
    g_autofree char *path = g_build_filename(dir, "legacy.ini", NULL);
    g_assert_true(g_file_set_contents(path, ini, size, NULL));
    g_autofree char *disk = NULL;
    g_assert_true(g_file_get_contents(path, &disk, &size, NULL));
    g_assert_true(tio_quick_presets_decode(&b, disk, size, NULL));
    g_unlink(path); g_rmdir(dir);
    equal(tio_quick_groups_ensure(&a), tio_quick_groups_ensure(&b));
    const char *bad[] = {"", "[quick-buttons]\nversion=2\n", "[quick-buttons]\nversion=1\n[button-1]\nlabel=x\npayload=GG\nmode=1\nending=0\ncrc=0\ndelay=0\n"};
    for (guint i = 0; i < G_N_ELEMENTS(bad); i++) {
        g_assert_false(tio_quick_presets_decode(&b, bad[i], strlen(bad[i]), NULL));
        equal(a.quick_groups, b.quick_groups);
    }
    tio_session_config_clear(&a); tio_session_config_clear(&b);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/wave9/groups/formats-recovery", persistence);
    g_test_add_func("/wave9/groups/legacy-ini", legacy_ini);
    return g_test_run();
}
