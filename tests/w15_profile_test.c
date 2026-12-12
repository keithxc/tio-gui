/* SPDX-License-Identifier: GPL-3.0-only */
#include <glib.h>
#include <gio/gio.h>
#include <json-glib/json-glib.h>
#include "workspace_profile.h"
#include "quick_groups.h"
#include "sequence.h"
#include "serial_parity_ui.h"

static gchar *replace_string(const char *text, const char *before, const char *after)
{
    const char *found = strstr(text, before); g_assert_nonnull(found);
    GString *out = g_string_new_len(text, found - text); g_string_append(out, after);
    g_string_append(out, found + strlen(before)); return g_string_free(out, FALSE);
}
static void replace_owned(gchar **slot, const char *value) { g_free(*slot); *slot = g_strdup(value); }
static void sample(TioSettings *settings)
{
    tio_settings_init(settings);
    TioSessionConfig *c = &settings->defaults;
    replace_owned(&c->device, "/dev/SECRET-device"); replace_owned(&c->device_id, "SECRET-identity");
    replace_owned(&c->log_directory, "/SECRET-path"); replace_owned(&c->log_file, "SECRET-file");
    replace_owned(&c->exclude_devices, "SECRET-exclude"); tio_settings_push_history(settings, "SECRET-history");
    replace_owned(&c->baud, "921600"); c->dtr_default = 2; c->rts_default = 1; c->line_pulse_ms = 250;
    c->rs485 = TRUE; replace_owned(&c->rs485_config, "RTS_ON_SEND=1,RX_DURING_TX");
    c->capture_part_mb = 5; c->capture_part_seconds = 123; c->capture_keep_files = 7; c->capture_disk_mb = 99;
    c->log_rotate_mb = 5; c->log_rotate_seconds = 3600; c->log_keep_files = 9;
    c->timed_interval_ms = 750; c->timed_count = 17;
    c->quick_groups = tio_quick_groups_new();
    TioQuickGroup *group = tio_quick_group_add(c->quick_groups, "Board commands", NULL);
    TioQuickCommand command = {.label = "Frame", .payload = "00 ff 0a", .mode = 1, .ending = 3,
        .crc = 2, .delay = 750, .color = 3};
    g_assert_true(tio_quick_command_set(group, 0, &command, NULL));
    tio_settings_store_profile(settings, "Bench", c);
    tio_settings_add_tab(settings, c);
    TioSessionConfig second; tio_session_config_init(&second); tio_session_config_copy(&second, c);
    replace_owned(&second.baud, "57600"); replace_owned(&second.tab_name, "Sensor"); replace_owned(&second.parity, "mark");
    second.timed_interval_ms = 3000; second.log_rotate_mb = 10;
    tio_settings_add_tab(settings, &second); tio_session_config_clear(&second);
    TioSequence *sequence = tio_sequence_new("Handshake"); sequence->repeat_count = 3;
    tio_sequence_add(sequence, "AT", 0, 3, 0, 100);
    TioSequenceStep *step = sequence->steps->pdata[0]; step->expect_mode = 1;
    step->expect = g_strdup("OK"); step->timeout_ms = 1000;
    g_ptr_array_add(settings->sequences, tio_sequence_encode(sequence, NULL)); tio_sequence_free(sequence);
    replace_owned(&settings->highlight_rules, "[rule:Boot]\npattern=READY\nmode=literal\nswatch=ok\n");
}
static void roundtrip(void)
{
    TioSettings source, decoded; sample(&source); tio_settings_init(&decoded);
    g_autoptr(GError) error = NULL;
    g_autofree gchar *json = tio_workspace_profile_encode(&source, &error);
    g_assert_no_error(error); g_assert_nonnull(json);
    g_assert_null(strstr(json, "SECRET")); g_assert_null(strstr(json, "device"));
    g_assert_null(strstr(json, "log_directory")); g_assert_nonnull(strstr(json, "\"schema_version\":1"));
    g_assert_true(tio_workspace_profile_decode(&decoded, json, strlen(json), &error)); g_assert_no_error(error);
    g_autofree gchar *again = tio_workspace_profile_encode(&decoded, &error);
    g_assert_no_error(error); g_assert_cmpstr(again, ==, json);
    g_assert_cmpstr(decoded.defaults.baud, ==, "921600"); g_assert_null(decoded.defaults.device);
    g_assert_cmpuint(decoded.defaults.dtr_default, ==, 2); g_assert_cmpuint(decoded.defaults.rts_default, ==, 1);
    g_assert_cmpuint(decoded.defaults.line_pulse_ms, ==, 250); g_assert_true(decoded.defaults.rs485);
    g_assert_cmpstr(decoded.defaults.rs485_config, ==, "RTS_ON_SEND=1,RX_DURING_TX");
    g_assert_cmpuint(decoded.defaults.capture_part_mb, ==, 5); g_assert_cmpuint(decoded.defaults.capture_part_seconds, ==, 123);
    g_assert_cmpuint(decoded.defaults.capture_keep_files, ==, 7); g_assert_cmpuint(decoded.defaults.capture_disk_mb, ==, 99);
    g_assert_cmpuint(decoded.defaults.log_rotate_mb, ==, 5); g_assert_cmpuint(decoded.defaults.log_rotate_seconds, ==, 3600);
    g_assert_cmpuint(decoded.defaults.log_keep_files, ==, 9); g_assert_cmpuint(decoded.defaults.timed_interval_ms, ==, 750);
    g_assert_cmpuint(decoded.defaults.timed_count, ==, 17); g_assert_cmpuint(decoded.history->len, ==, 0);
    g_assert_cmpuint(decoded.tab_configs->len, ==, 2);
    TioSessionConfig *second = decoded.tab_configs->pdata[1];
    g_assert_cmpstr(second->parity, ==, "mark");
    g_assert_cmpstr(second->baud, ==, "57600"); g_assert_cmpstr(second->tab_name, ==, "Sensor");
    g_assert_cmpuint(second->timed_interval_ms, ==, 3000); g_assert_cmpuint(second->log_rotate_mb, ==, 10);
    g_assert_null(second->device); g_assert_cmpstr(second->log_directory, ==, "");
    TioQuickGroup *group = decoded.defaults.quick_groups->pdata[0];
    TioQuickCommand *command = group->commands->pdata[0];
    g_assert_cmpstr(command->payload, ==, "00 ff 0a"); g_assert_cmpuint(command->mode, ==, 1);
    g_assert_cmpuint(command->ending, ==, 3); g_assert_cmpuint(command->crc, ==, 2); g_assert_cmpuint(command->delay, ==, 750);
    TioProfile *profile = tio_settings_find_profile(&decoded, "Bench"); g_assert_nonnull(profile);
    g_assert_cmpuint(profile->session.log_keep_files, ==, 9); g_assert_null(profile->session.device);
    TioSequence *sequence = tio_sequence_decode(decoded.sequences->pdata[0], strlen(decoded.sequences->pdata[0]), &error);
    g_assert_no_error(error); g_assert_nonnull(sequence); g_assert_cmpuint(sequence->repeat_count, ==, 3);
    TioSequenceStep *step = sequence->steps->pdata[0]; g_assert_cmpstr(step->expect, ==, "OK");
    g_assert_cmpuint(step->timeout_ms, ==, 1000); tio_sequence_free(sequence);
    tio_settings_clear(&source); tio_settings_clear(&decoded);
}
static void reject_mutation(const char *json, const char *before, const char *after)
{
    TioSettings target; tio_settings_init(&target); replace_owned(&target.defaults.baud, "57600");
    g_autofree gchar *bad = replace_string(json, before, after); g_autoptr(GError) error = NULL;
    g_assert_false(tio_workspace_profile_decode(&target, bad, strlen(bad), &error)); g_assert_nonnull(error);
    g_assert_cmpstr(target.defaults.baud, ==, "57600"); g_assert_cmpuint(target.profiles->len, ==, 0);
    tio_settings_clear(&target);
}
static void reject_invalid(void)
{
    TioSettings source; sample(&source); g_autofree gchar *json = tio_workspace_profile_encode(&source, NULL); g_assert_nonnull(json);
    reject_mutation(json, "\"schema_version\":1", "\"schema_version\":2");
    reject_mutation(json, "\"schema_version\":1", "\"schema_version\":1,\"schema_version\":1");
    reject_mutation(json, "\"schema_version\":1", "\"schema_version\":1,\"device\":\"/dev/evil\"");
    reject_mutation(json, "\"baud\":\"921600\"", "\"baud\":\"921600; touch /tmp/evil\"");
    reject_mutation(json, "\"baud\":\"921600\"", "\"baud\":921600");
    reject_mutation(json, "\"baud\":\"921600\"", "\"baud\":\"0\"");
    reject_mutation(json, "\"data_bits\":\"8\"", "\"data_bits\":\"9\"");
    reject_mutation(json, "\"stop_bits\":\"1\"", "\"stop_bits\":\"3\"");
    reject_mutation(json, "\"flow\":\"none\"", "\"flow\":\"evil\"");
    reject_mutation(json, "\"reconnect\":true", "\"reconnect\":1");
    reject_mutation(json, "\"capture_keep_files\":7", "\"capture_keep_files\":0");
    reject_mutation(json, "\"rs485_config\":\"RTS_ON_SEND=1,RX_DURING_TX\"", "\"rs485_config\":\"EXEC=/tmp/hook\"");
    reject_mutation(json, "\"log_rotate_mb\":5", "\"log_rotate_mb\":7");
    reject_mutation(json, "\"log_rotate_seconds\":3600", "\"log_rotate_seconds\":30");
    reject_mutation(json, "\"timed_interval_ms\":750", "\"timed_interval_ms\":99");
    reject_mutation(json, "\"timed_count\":17", "\"timed_count\":1000001");
    reject_mutation(json, "\"delay\":750", "\"delay\":60001");
    reject_mutation(json, "\"legacy\":0", "\"legacy\":1");
    reject_mutation(json, "\"payload\":\"00 ff 0a\"", "\"payload\":\"zz\"");
    reject_mutation(json, "\"name\":\"Bench\"", "\"name\":\"Bench\\u0000evil\"");
    reject_mutation(json, "\"crc\":2", "\"crc\":2.0");
    reject_mutation(json, "\"schema_version\":1", "/*comment*/\"schema_version\":1");
    reject_mutation(json, "\"defaults\":{", "\"defaults\":{\"baud\":\"1\",");
    g_autofree gchar *invalid_utf8 = g_strconcat(json, "\xff", NULL);
    TioSettings utf8_target; tio_settings_init(&utf8_target);
    g_assert_false(tio_workspace_profile_decode(&utf8_target, invalid_utf8, strlen(invalid_utf8), NULL));
    tio_settings_clear(&utf8_target);
    g_autofree gchar *trailing = g_strconcat(json, "garbage", NULL);
    TioSettings target; tio_settings_init(&target);
    g_assert_false(tio_workspace_profile_decode(&target, trailing, strlen(trailing), NULL));
    g_assert_false(tio_workspace_profile_decode(&target, json, TIO_WORKSPACE_PROFILE_BYTES + 1, NULL));
    g_assert_false(tio_workspace_profile_decode(&target, "[[[[[[[[[[[[[0]]]]]]]]]]]]]", 27, NULL));
    tio_settings_clear(&target); tio_settings_clear(&source);
}
static void merge_replace(void)
{
    TioSettings current, incoming, merge, replacement;
    sample(&current); sample(&incoming); tio_settings_init(&merge); tio_settings_init(&replacement);
    replace_owned(&current.defaults.baud, "9600");
    TioProfile *profile = tio_settings_find_profile(&current, "Bench"); replace_owned(&profile->session.baud, "19200");
    tio_settings_store_profile(&incoming, "New board", &incoming.defaults);
    tio_settings_clear_tabs(&current); tio_settings_add_tab(&current, &current.defaults);
    g_autoptr(GError) error = NULL; g_autofree gchar *summary = NULL;
    g_assert_true(tio_workspace_profile_prepare(&merge, &current, &incoming, FALSE, &summary, &error)); g_assert_no_error(error);
    g_assert_nonnull(strstr(summary, "Bench")); g_assert_nonnull(strstr(summary, "Handshake"));
    g_assert_cmpstr(merge.defaults.baud, ==, "9600"); g_assert_cmpuint(merge.profiles->len, ==, 2);
    g_assert_cmpstr(tio_settings_find_profile(&merge, "Bench")->session.baud, ==, "19200");
    g_assert_cmpstr(merge.defaults.device, ==, "/dev/SECRET-device"); g_assert_cmpuint(merge.history->len, ==, 1);
    g_assert_true(tio_workspace_profile_prepare(&replacement, &current, &incoming, TRUE, NULL, &error)); g_assert_no_error(error);
    g_assert_cmpstr(replacement.defaults.baud, ==, "921600"); g_assert_cmpstr(current.defaults.baud, ==, "9600");
    g_assert_cmpstr(replacement.defaults.device, ==, "/dev/SECRET-device");
    g_assert_cmpstr(replacement.defaults.log_directory, ==, "/SECRET-path");
    g_assert_cmpstr(tio_settings_find_profile(&replacement, "Bench")->session.device, ==, "/dev/SECRET-device");
    g_assert_null(tio_settings_find_profile(&replacement, "New board")->session.device);
    g_assert_cmpuint(replacement.tab_configs->len, ==, 2);
    g_assert_cmpstr(((TioSessionConfig *)replacement.tab_configs->pdata[1])->baud, ==, "57600");
    g_assert_null(((TioSessionConfig *)replacement.tab_configs->pdata[1])->device);
    g_assert_cmpstr(((TioSessionConfig *)replacement.tab_configs->pdata[0])->baud, ==, "921600");
    g_assert_cmpstr(((TioSessionConfig *)replacement.tab_configs->pdata[0])->device, ==, "/dev/SECRET-device");
    /* A failed candidate preparation cannot mutate the caller's previous one. */
    incoming.defaults.timed_interval_ms = 0;
    g_assert_false(tio_workspace_profile_prepare(&replacement, &current, &incoming, TRUE, NULL, &error));
    g_assert_nonnull(error); g_assert_cmpstr(replacement.defaults.baud, ==, "921600");
    tio_settings_clear(&current); tio_settings_clear(&incoming); tio_settings_clear(&merge); tio_settings_clear(&replacement);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_assert_cmpstr(tio_serial_parity_value(tio_serial_parity_index("mark")), ==, "mark");
    g_assert_cmpstr(tio_serial_parity_value(tio_serial_parity_index("space")), ==, "space"); g_test_add_func("/w15/profile/roundtrip", roundtrip);
    g_test_add_func("/w15/profile/reject", reject_invalid); g_test_add_func("/w15/profile/merge-replace", merge_replace);
    return g_test_run();
}
