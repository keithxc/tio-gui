/* SPDX-License-Identifier: GPL-3.0-only */
#include "settings.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#ifdef G_OS_WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

static const char *test_executable;

typedef struct {
    gchar *directory;
    gchar *primary;
    gchar *backup;
} StoreFixture;

static void remove_tree(const char *path)
{
    if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
        g_autoptr(GDir) directory = g_dir_open(path, 0, NULL);
        g_assert_nonnull(directory);
        const char *name;
        while ((name = g_dir_read_name(directory)) != NULL) {
            g_autofree gchar *child = g_build_filename(path, name, NULL);
            remove_tree(child);
        }
        g_clear_pointer(&directory, g_dir_close);
        g_assert_cmpint(g_rmdir(path), ==, 0);
    } else {
        g_assert_cmpint(g_remove(path), ==, 0);
    }
}

static void setup(StoreFixture *fixture, gconstpointer unused)
{
    (void)unused;
    g_autoptr(GError) error = NULL;
    fixture->directory = g_dir_make_tmp("tio-settings-store-XXXXXX", &error);
    g_assert_no_error(error);
    fixture->primary = g_build_filename(fixture->directory, "config.ini", NULL);
    fixture->backup = g_strconcat(fixture->primary, ".bk", NULL);
}

static void teardown(StoreFixture *fixture, gconstpointer unused)
{
    (void)unused;
    remove_tree(fixture->directory);
    g_free(fixture->primary);
    g_free(fixture->backup);
    g_free(fixture->directory);
}

static gchar *read_bytes(const char *path)
{
    gchar *contents = NULL;
    g_autoptr(GError) error = NULL;
    g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
    g_assert_no_error(error);
    return contents;
}

/* Deliberate truncations bypass the production writer and its atomic rename. */
static void write_bytes(const char *path, const char *contents, gsize length)
{
    FILE *file = g_fopen(path, "wb");
    g_assert_nonnull(file);
    g_assert_true(fwrite(contents, 1, length, file) == length);
    g_assert_cmpint(fclose(file), ==, 0);
}

static void assert_bytes(const char *path, const char *expected)
{
    g_autofree gchar *contents = read_bytes(path);
    g_assert_cmpstr(contents, ==, expected);
}

static void replace(gchar **destination, const char *value)
{
    g_free(*destination);
    *destination = g_strdup(value);
}

static void fill_session(TioSessionConfig *session, guint index)
{
    g_autofree gchar *name = g_strdup_printf("Board %u — 测试", index);
    replace(&session->tab_name, name);
    replace(&session->device, "/dev/tty-example");
    replace(&session->device_id, "/dev/serial/by-id/example-device");
    replace(&session->baud, "250000");
    replace(&session->data_bits, "7");
    replace(&session->stop_bits, "2");
    replace(&session->parity, "odd");
    replace(&session->flow, "hard");
    session->capture_part_mb = 32;
    session->capture_part_seconds = 120;
    session->capture_keep_files = 17;
    session->capture_disk_mb = 256;
    session->reconnect = FALSE;
    session->connection_notify = TRUE;
    session->connection_sound = TRUE;
    session->auto_connect = 2;
    replace(&session->exclude_devices, "tty-example-ignored");
    replace(&session->exclude_drivers, "example-driver");
    replace(&session->exclude_tids, "example-id");
    session->dtr_default = 1;
    session->rts_default = 2;
    session->line_pulse_ms = 250;
    session->rs485 = TRUE;
    replace(&session->rs485_config, "RTS_ON_SEND=1,RX_DURING_TX");
    session->local_echo = TRUE;
    session->hex_output = TRUE;
    session->timestamps = TRUE;
    replace(&session->timestamp_format, "24hour-delta");
    replace(&session->line_ending, "crlf");
    session->output_delay = 12;
    session->output_line_delay = 34;
    session->logging = TRUE;
    replace(&session->log_directory, "example-logs");
    replace(&session->log_file, "capture.log");
    session->log_append = TRUE;
    session->log_strip = FALSE;
    for (guint i = 0; i < TIO_GUI_QUICK_BUTTON_COUNT; ++i) {
        g_autofree gchar *label = g_strdup_printf("Command %u", i);
        replace(&session->quick_labels[i], i == 0 ? "" : label);
        replace(&session->quick_payloads[i], i == 0 ? "" : "AT\r\n;\\x00");
        session->quick_delays[i] = 17 + i;
        session->quick_modes[i] = i % 2;
        session->quick_endings[i] = i;
        session->quick_crcs[i] = i;
    }
}

static void fill_settings(TioSettings *settings)
{
    tio_settings_init(settings);
    fill_session(&settings->defaults, 0);
    replace(&settings->language, "en");
    replace(&settings->theme, "dark");
    settings->native_tools_version = 1;
    settings->font_size = 19;
    replace(&settings->active_profile, "Second board");
    settings->show_all_ttys = TRUE;
    settings->advanced_expanded = TRUE;
    settings->log_warning_mb = 512;
    settings->restore_tabs = FALSE;
    replace(&settings->highlight_rules, "ERROR;红色\nWARN;orange");
    g_ptr_array_add(settings->sequences, g_strdup("sequence-one;AT\\r;25"));
    g_ptr_array_add(settings->sequences, g_strdup("sequence-two;00 FF;50"));
    tio_settings_push_history(settings, "first;command");
    tio_settings_push_history(settings, "second\ncommand");
    for (guint i = 1; i <= 3; ++i) {
        TioSessionConfig session;
        tio_session_config_init(&session);
        fill_session(&session, i);
        session.output_delay += i;
        tio_settings_add_tab(settings, &session);
        if (i < 3)
            tio_settings_store_profile(settings, i == 1 ? "First board" : "Second board", &session);
        tio_session_config_clear(&session);
    }
}

static void assert_session(const TioSessionConfig *actual, const TioSessionConfig *expected)
{
#define STRING_FIELD(field) g_assert_cmpstr(actual->field, ==, expected->field)
#define VALUE_FIELD(field) g_assert_true(actual->field == expected->field)
    STRING_FIELD(tab_name); STRING_FIELD(device); STRING_FIELD(device_id);
    STRING_FIELD(baud); STRING_FIELD(data_bits); STRING_FIELD(stop_bits);
    STRING_FIELD(parity); STRING_FIELD(flow); STRING_FIELD(exclude_devices);
    STRING_FIELD(exclude_drivers); STRING_FIELD(exclude_tids); STRING_FIELD(rs485_config);
    STRING_FIELD(timestamp_format); STRING_FIELD(line_ending);
    STRING_FIELD(log_directory); STRING_FIELD(log_file);
    VALUE_FIELD(capture_part_mb); VALUE_FIELD(capture_part_seconds);
    VALUE_FIELD(capture_keep_files); VALUE_FIELD(capture_disk_mb);
    VALUE_FIELD(reconnect); VALUE_FIELD(connection_notify); VALUE_FIELD(connection_sound);
    VALUE_FIELD(auto_connect); VALUE_FIELD(dtr_default); VALUE_FIELD(rts_default);
    VALUE_FIELD(line_pulse_ms); VALUE_FIELD(rs485); VALUE_FIELD(local_echo);
    VALUE_FIELD(hex_output); VALUE_FIELD(timestamps); VALUE_FIELD(output_delay);
    VALUE_FIELD(output_line_delay); VALUE_FIELD(logging); VALUE_FIELD(log_append);
    VALUE_FIELD(log_strip);
    for (guint i = 0; i < TIO_GUI_QUICK_BUTTON_COUNT; ++i) {
        STRING_FIELD(quick_labels[i]); STRING_FIELD(quick_payloads[i]);
        VALUE_FIELD(quick_delays[i]); VALUE_FIELD(quick_modes[i]);
        VALUE_FIELD(quick_endings[i]); VALUE_FIELD(quick_crcs[i]);
    }
#undef STRING_FIELD
#undef VALUE_FIELD
}

static void assert_settings(const TioSettings *actual, const TioSettings *expected)
{
    assert_session(&actual->defaults, &expected->defaults);
    g_assert_cmpstr(actual->language, ==, expected->language);
    g_assert_cmpstr(actual->theme, ==, expected->theme);
    g_assert_cmpstr(actual->active_profile, ==, expected->active_profile);
    g_assert_cmpstr(actual->highlight_rules, ==, expected->highlight_rules);
    g_assert_cmpuint(actual->native_tools_version, ==, expected->native_tools_version);
    g_assert_cmpuint(actual->font_size, ==, expected->font_size);
    g_assert_true(actual->show_all_ttys == expected->show_all_ttys);
    g_assert_true(actual->advanced_expanded == expected->advanced_expanded);
    g_assert_cmpuint(actual->log_warning_mb, ==, expected->log_warning_mb);
    g_assert_true(actual->restore_tabs == expected->restore_tabs);
    g_assert_cmpuint(actual->history->len, ==, expected->history->len);
    g_assert_cmpuint(actual->sequences->len, ==, expected->sequences->len);
    g_assert_cmpuint(actual->profiles->len, ==, expected->profiles->len);
    g_assert_cmpuint(actual->tab_configs->len, ==, expected->tab_configs->len);
    for (guint i = 0; i < actual->history->len; ++i)
        g_assert_cmpstr(g_ptr_array_index(actual->history, i), ==, g_ptr_array_index(expected->history, i));
    for (guint i = 0; i < actual->sequences->len; ++i)
        g_assert_cmpstr(g_ptr_array_index(actual->sequences, i), ==, g_ptr_array_index(expected->sequences, i));
    for (guint i = 0; i < actual->profiles->len; ++i) {
        const TioProfile *left = g_ptr_array_index(actual->profiles, i);
        const TioProfile *right = g_ptr_array_index(expected->profiles, i);
        g_assert_cmpstr(left->name, ==, right->name);
        assert_session(&left->session, &right->session);
    }
    for (guint i = 0; i < actual->tab_configs->len; ++i)
        assert_session(g_ptr_array_index(actual->tab_configs, i), g_ptr_array_index(expected->tab_configs, i));
}

static void save_store(const TioSettings *settings, const char *path)
{
    /* Catch hidden generation/slot mutations through the const input, too. */
    TioSettings before;
    memcpy(&before, settings, sizeof before);
    g_autoptr(GError) error = NULL;
    g_assert_true(tio_settings_save_to_store(settings, path, &error));
    g_assert_no_error(error);
    g_assert_true(memcmp(&before, settings, sizeof before) == 0);
}

static void assert_loaded(const char *path, const TioSettings *expected)
{
    TioSettings actual;
    tio_settings_init(&actual);
    g_autoptr(GError) error = NULL;
    g_assert_true(tio_settings_load_from_store(&actual, path, &error));
    g_assert_no_error(error);
    assert_settings(&actual, expected);
    /* Reusing a live settings object must replace arrays, not append again. */
    g_assert_true(tio_settings_load_from_store(&actual, path, &error));
    g_assert_no_error(error);
    assert_settings(&actual, expected);
    tio_settings_clear(&actual);
}

static void assert_font(const char *path, guint expected)
{
    TioSettings actual;
    tio_settings_init(&actual);
    g_autoptr(GError) error = NULL;
    g_assert_true(tio_settings_load_from_store(&actual, path, &error));
    g_assert_no_error(error);
    g_assert_cmpuint(actual.font_size, ==, expected);
    tio_settings_clear(&actual);
}

/* Build on-disk fixtures directly from the documented wire format, independently
 * of save_to_store. This also exercises unsigned serial-number comparisons. */
static gchar *framed(const char *payload, guint64 sequence)
{
    g_autofree gchar *number = g_strdup_printf("%" G_GUINT64_FORMAT, sequence);
    g_autofree gchar *checked = g_strconcat(number, "\n", payload, NULL);
    g_autofree gchar *digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, checked, -1);
    return g_strdup_printf("[storage]\nversion=1\nsequence=%s\nsha256=%s\n\n%s", number, digest, payload);
}

static void write_frame(const char *path, const char *payload, guint64 sequence)
{
    g_autofree gchar *contents = framed(payload, sequence);
    write_bytes(path, contents, strlen(contents));
}

static gchar *assert_frame(const char *path, guint64 sequence)
{
    g_autofree gchar *contents = read_bytes(path);
    const char *separator = strstr(contents, "\n\n");
    g_assert_nonnull(separator);
    const char *payload = separator + 2;
    g_autofree gchar *expected = framed(payload, sequence);
    g_assert_cmpstr(contents, ==, expected);
    g_assert_null(strstr(payload, "[storage]"));
    return g_strdup(payload);
}
