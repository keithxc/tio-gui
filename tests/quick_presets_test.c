/* SPDX-License-Identifier: GPL-3.0-only */
#include "quick_presets.h"
#include "quick_preset_io.h"
#include <glib/gstdio.h>
#include <string.h>
static void roundtrip(void)
{
    TioSettings source, restored;
    tio_settings_init(&source);
    tio_settings_init(&restored);
    TioSessionConfig *config = &source.defaults;
    g_free(config->quick_payloads[0]);
    config->quick_payloads[0] = g_strdup("01 03 00 00 00 0A");
    config->quick_modes[0] = 1;
    config->quick_crcs[0] = 2;
    config->quick_endings[0] = 3;
    config->quick_delays[0] = 170;
    gsize length;
    g_autofree gchar *encoded = tio_quick_presets_encode(config, &length);
    g_assert_null(strstr(encoded, "log-directory"));
    g_assert_null(strstr(encoded, "device="));
    g_assert_true(tio_quick_presets_decode(&restored.defaults, encoded, length, NULL));
    g_assert_cmpstr(restored.defaults.quick_payloads[0], ==, config->quick_payloads[0]);
    g_assert_cmpuint(restored.defaults.quick_crcs[0], ==, 2);
    g_assert_cmpuint(restored.defaults.quick_delays[0], ==, 170);
    /* A corrupt later row must leave every previous row unchanged. */
    g_autofree gchar *bad = g_strdup(encoded);
    char *version = strstr(bad, "delay=0");
    g_assert_nonnull(version);
    memcpy(version, "delay=x", 7);
    g_autoptr(GError) error = NULL;
    g_assert_false(tio_quick_presets_decode(&restored.defaults, bad, length, &error));
    g_assert_nonnull(error);
    g_assert_cmpstr(restored.defaults.quick_payloads[0], ==, config->quick_payloads[0]);
    g_autofree gchar *directory = g_dir_make_tmp("tio-settings-test-XXXXXX", NULL);
    g_autofree gchar *path = g_build_filename(directory, "config.ini", NULL);
    g_assert_true(tio_settings_save_to_file(&source, path, NULL));
    g_assert_true(tio_settings_load_from_file(&restored, path, NULL));
    g_assert_cmpuint(restored.defaults.quick_modes[0], ==, 1);
    g_assert_cmpuint(restored.defaults.quick_endings[0], ==, 3);
    g_assert_cmpuint(restored.defaults.quick_crcs[0], ==, 2);
    g_assert_cmpuint(restored.defaults.quick_delays[0], ==, 170);
    g_free(source.defaults.device);
    source.defaults.device = g_strdup("/dev/serial/by-id/private-device");
    g_free(source.defaults.log_directory);
    source.defaults.log_directory = g_strdup("/home/private-user/private-logs");
    tio_settings_push_history(&source, "private-command-history");
    tio_settings_store_profile(&source, "Board", &source.defaults);
    g_assert_true(tio_settings_export_portable(&source, path, NULL));
    g_autofree gchar *portable = NULL;
    g_assert_true(g_file_get_contents(path, &portable, NULL, NULL));
    g_assert_null(strstr(portable, "private-device"));
    g_assert_null(strstr(portable, "private-user"));
    g_assert_null(strstr(portable, "private-command-history"));
    g_assert_nonnull(strstr(portable, "profile:Board"));
    g_assert_cmpstr(source.defaults.log_directory, ==, "/home/private-user/private-logs");
    g_unlink(path);
    g_rmdir(directory);
    tio_settings_clear(&source);
    tio_settings_clear(&restored);
}

static void settings_restore_default(void)
{
    TioSettings settings;
    tio_settings_init(&settings);
    g_assert_true(settings.restore_tabs);
    g_assert_cmpuint(settings.tab_configs->len, ==, 0);
    tio_settings_clear(&settings);
}

static void settings_restore_legacy(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-settings-test-XXXXXX", NULL);
    g_assert_nonnull(directory);
    g_autofree gchar *path = g_build_filename(directory, "config.ini", NULL);
    g_assert_true(g_file_set_contents(path,
        "[general]\nlanguage=en\n[session]\ndevice=/dev/ttyUSB0\n", -1, NULL));
    TioSettings settings;
    tio_settings_init(&settings);
    g_assert_true(tio_settings_load_from_file(&settings, path, NULL));
    g_assert_true(settings.restore_tabs);
    g_assert_cmpstr(settings.defaults.device, ==, "/dev/ttyUSB0");
    tio_settings_clear(&settings);
    g_unlink(path);
    g_rmdir(directory);
}

static void settings_restore_disabled_roundtrip(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-settings-test-XXXXXX", NULL);
    g_assert_nonnull(directory);
    g_autofree gchar *path = g_build_filename(directory, "config.ini", NULL);
    g_assert_true(g_file_set_contents(path,
        "[general]\nrestore-tabs=false\n", -1, NULL));
    TioSettings source, restored;
    tio_settings_init(&source);
    tio_settings_init(&restored);
    g_assert_true(tio_settings_load_from_file(&source, path, NULL));
    g_assert_false(source.restore_tabs);
    g_assert_true(tio_settings_save_to_file(&source, path, NULL));
    g_assert_true(tio_settings_load_from_file(&restored, path, NULL));
    g_assert_false(restored.restore_tabs);
    tio_settings_clear(&source);
    tio_settings_clear(&restored);
    g_unlink(path);
    g_rmdir(directory);
}

static void settings_tabs_roundtrip(void)
{
    const char *names[] = {"Board C", "Board A", "Board B"};
    const char *devices[] = {"/dev/ttyUSB2", "/dev/ttyUSB0", "/dev/ttyUSB1"};
    const char *bauds[] = {"9600", "115200", "57600"};
    TioSettings source, restored;
    tio_settings_init(&source);
    tio_settings_init(&restored);
    for (guint i = 0; i < G_N_ELEMENTS(names); ++i) {
        TioSessionConfig config;
        tio_session_config_init(&config);
        g_free(config.tab_name);
        config.tab_name = g_strdup(names[i]);
        g_free(config.device);
        config.device = g_strdup(devices[i]);
        g_free(config.baud);
        config.baud = g_strdup(bauds[i]);
        tio_settings_add_tab(&source, &config);
        tio_session_config_clear(&config);
    }
    g_autofree gchar *directory = g_dir_make_tmp("tio-settings-test-XXXXXX", NULL);
    g_assert_nonnull(directory);
    g_autofree gchar *path = g_build_filename(directory, "config.ini", NULL);
    g_assert_true(tio_settings_save_to_file(&source, path, NULL));
    g_assert_true(tio_settings_load_from_file(&restored, path, NULL));
    g_assert_true(restored.restore_tabs);
    g_assert_cmpuint(restored.tab_configs->len, ==, G_N_ELEMENTS(names));
    for (guint i = 0; i < G_N_ELEMENTS(names); ++i) {
        const TioSessionConfig *config = g_ptr_array_index(restored.tab_configs, i);
        g_assert_cmpstr(config->tab_name, ==, names[i]);
        g_assert_cmpstr(config->device, ==, devices[i]);
        g_assert_cmpstr(config->baud, ==, bauds[i]);
    }
    tio_settings_clear(&source);
    tio_settings_clear(&restored);
    g_unlink(path);
    g_rmdir(directory);
}

/* Exercise the same header-local GIO implementation used by the console without
 * requiring a display, network service, or an application build. */
typedef struct {
    GMainLoop *loop;
    GFile *file;
    GBytes *bytes;
    GError *error;
    gboolean writing, ok, done, applied;
    GWeakRef editor;
    GCancellable *guard;
} PresetIoResult;
static gboolean io_timeout(gpointer data)
{
    (void)data;
    g_error("Preset asynchronous I/O did not complete within the test deadline");
    return G_SOURCE_REMOVE;
}
static void preset_io_done(GObject *source, GAsyncResult *result, gpointer data)
{
    PresetIoResult *io = data;
    g_assert_true(source == G_OBJECT(io->file));
    g_assert_true(g_main_context_is_owner(g_main_loop_get_context(io->loop)));
    if (io->writing) io->ok = tio_quick_preset_write_finish(result, &io->error);
    else {
        io->bytes = tio_quick_preset_read_finish(result, &io->error);
        io->ok = io->bytes != NULL;
    }
    if (io->guard) {
        g_autoptr(GObject) editor = g_weak_ref_get(&io->editor);
        io->applied = editor && tio_quick_request_current(editor, io->guard) && io->ok;
    }
    io->done = TRUE;
    g_main_loop_quit(io->loop);
}
static PresetIoResult preset_io(GFile *file, GBytes *bytes, GCancellable *cancel)
{
    g_autoptr(GMainContext) context = g_main_context_new();
    PresetIoResult io = {.file = file, .writing = bytes != NULL};
    io.loop = g_main_loop_new(context, FALSE);
    g_autoptr(GSource) timeout = g_timeout_source_new_seconds(10);
    g_source_set_callback(timeout, io_timeout, NULL, NULL);
    g_source_attach(timeout, context);
    g_main_context_push_thread_default(context);
    if (bytes) tio_quick_preset_write_async(file, bytes, cancel, preset_io_done, &io);
    else tio_quick_preset_read_async(file, cancel, preset_io_done, &io);
    /* Never invoke the caller inline, even for size/pre-cancellation failures. */
    g_assert_false(io.done);
    g_main_loop_run(io.loop);
    g_main_context_pop_thread_default(context);
    g_source_destroy(timeout);
    g_main_loop_unref(io.loop);
    io.loop = NULL;
    return io;
}
static void preset_io_clear(PresetIoResult *io)
{
    g_clear_pointer(&io->bytes, g_bytes_unref);
    g_clear_error(&io->error);
}
static void async_roundtrip(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-preset-io-XXXXXX", NULL);
    g_assert_nonnull(directory);
    g_autofree gchar *path = g_build_filename(directory, "buttons.ini", NULL);
    g_autoptr(GFile) file = g_file_new_for_path(path);
    TioSessionConfig config, restored;
    tio_session_config_init(&config);
    tio_session_config_init(&restored);
    gsize length = 0;
    gchar *encoded = tio_quick_presets_encode(&config, &length);
    g_autoptr(GBytes) bytes = g_bytes_new_take(encoded, length);
    PresetIoResult write = preset_io(file, bytes, NULL);
    g_assert_true(write.ok);
    g_assert_no_error(write.error);
    PresetIoResult read = preset_io(file, NULL, NULL);
    g_assert_true(read.ok);
    g_assert_no_error(read.error);
    g_assert_true(g_bytes_equal(read.bytes, bytes));
    const char *contents = g_bytes_get_data(read.bytes, &length);
    g_assert_true(tio_quick_presets_decode(&restored, contents, length, NULL));
    for (guint i = 0; i < TIO_GUI_QUICK_BUTTON_COUNT; i++) {
        g_assert_cmpstr(restored.quick_labels[i], ==, config.quick_labels[i]);
        g_assert_cmpstr(restored.quick_payloads[i], ==, config.quick_payloads[i]);
        g_assert_cmpuint(restored.quick_modes[i], ==, config.quick_modes[i]);
        g_assert_cmpuint(restored.quick_endings[i], ==, config.quick_endings[i]);
        g_assert_cmpuint(restored.quick_crcs[i], ==, config.quick_crcs[i]);
        g_assert_cmpuint(restored.quick_delays[i], ==, config.quick_delays[i]);
    }
    tio_session_config_clear(&config);
    tio_session_config_clear(&restored);
    preset_io_clear(&write);
    preset_io_clear(&read);
    g_assert_cmpint(g_unlink(path), ==, 0);
    g_assert_cmpint(g_rmdir(directory), ==, 0);
}
static void async_byte_boundary(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-preset-limit-XXXXXX", NULL);
    g_assert_nonnull(directory);
    g_autofree gchar *path = g_build_filename(directory, "bytes.ini", NULL);
    g_autoptr(GFile) file = g_file_new_for_path(path);
    /* Ordinary bounded fixture tests I/O bytes, independently of INI parsing. */
    g_autofree gchar *buffer = g_malloc0(TIO_QUICK_PRESET_LIMIT + 1);
    memset(buffer, 'x', TIO_QUICK_PRESET_LIMIT + 1);
    g_autoptr(GBytes) exact = g_bytes_new(buffer, TIO_QUICK_PRESET_LIMIT);
    PresetIoResult write = preset_io(file, exact, NULL);
    g_assert_true(write.ok);
    preset_io_clear(&write);
    PresetIoResult read = preset_io(file, NULL, NULL);
    g_assert_true(read.ok);
    g_assert_cmpuint(g_bytes_get_size(read.bytes), ==, TIO_QUICK_PRESET_LIMIT);
    g_assert_true(g_bytes_equal(read.bytes, exact));
    preset_io_clear(&read);
    g_autoptr(GBytes) excess = g_bytes_new(buffer, TIO_QUICK_PRESET_LIMIT + 1);
    write = preset_io(file, excess, NULL);
    g_assert_false(write.ok);
    g_assert_error(write.error, G_IO_ERROR, G_IO_ERROR_NO_SPACE);
    preset_io_clear(&write);
    /* A rejected export must leave the previously written file intact. */
    read = preset_io(file, NULL, NULL);
    g_assert_true(read.ok);
    g_assert_true(g_bytes_equal(read.bytes, exact));
    preset_io_clear(&read);
    g_assert_true(g_file_set_contents(path, buffer, TIO_QUICK_PRESET_LIMIT + 1, NULL));
    read = preset_io(file, NULL, NULL);
    g_assert_false(read.ok);
    g_assert_error(read.error, G_IO_ERROR, G_IO_ERROR_NO_SPACE);
    preset_io_clear(&read);
    /* Empty data is an I/O success, but never a successful preset decode. */
    g_assert_true(g_file_set_contents(path, "", 0, NULL));
    read = preset_io(file, NULL, NULL);
    g_assert_true(read.ok);
    g_assert_cmpuint(g_bytes_get_size(read.bytes), ==, 0);
    TioSessionConfig unchanged;
    tio_session_config_init(&unchanged);
    g_autofree gchar *label = g_strdup(unchanged.quick_labels[0]);
    g_autoptr(GError) decode_error = NULL;
    g_assert_false(tio_quick_presets_decode(&unchanged, "", 0, &decode_error));
    g_assert_nonnull(decode_error);
    g_assert_cmpstr(unchanged.quick_labels[0], ==, label);
    tio_session_config_clear(&unchanged);
    preset_io_clear(&read);
    g_assert_cmpint(g_unlink(path), ==, 0);
    g_assert_cmpint(g_rmdir(directory), ==, 0);
}
static void async_failures(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-preset-failure-XXXXXX", NULL);
    g_assert_nonnull(directory);
    g_autofree gchar *path = g_build_filename(directory, "missing.ini", NULL);
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_autoptr(GFile) dir = g_file_new_for_path(directory);
    PresetIoResult read = preset_io(file, NULL, NULL);
    g_assert_false(read.ok);
    g_assert_nonnull(read.error);
    preset_io_clear(&read);
    g_autoptr(GBytes) bytes = g_bytes_new_static("preset", 6);
    PresetIoResult write = preset_io(dir, bytes, NULL);
    g_assert_false(write.ok);
    g_assert_nonnull(write.error);
    preset_io_clear(&write);
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    g_cancellable_cancel(cancel);
    read = preset_io(file, NULL, cancel);
    g_assert_false(read.ok);
    g_assert_error(read.error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    preset_io_clear(&read);
    write = preset_io(file, bytes, cancel);
    g_assert_false(write.ok);
    g_assert_error(write.error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    preset_io_clear(&write);
    g_assert_false(g_file_query_exists(file, NULL));
    /* Pathless GFiles reach their backend and report its actual result. */
    g_autoptr(GFile) pathless = g_file_new_for_uri("tio-preset-test:///buttons.ini");
    g_autofree gchar *local_path = g_file_get_path(pathless);
    g_assert_null(local_path);
    read = preset_io(pathless, NULL, NULL);
    g_assert_false(read.ok);
    g_assert_nonnull(read.error);
    preset_io_clear(&read);
    write = preset_io(pathless, bytes, NULL);
    g_assert_false(write.ok);
    g_assert_nonnull(write.error);
    preset_io_clear(&write);
    g_assert_cmpint(g_rmdir(directory), ==, 0);
}
static void pending_request_lifetime(void)
{
    g_autofree gchar *directory = g_dir_make_tmp("tio-preset-pending-XXXXXX", NULL);
    g_assert_nonnull(directory);
    g_autofree gchar *path = g_build_filename(directory, "buttons.ini", NULL);
    g_assert_true(g_file_set_contents(path, "ordinary preset fixture", -1, NULL));
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_autoptr(GMainContext) context = g_main_context_new();
    g_autoptr(GMainLoop) loop = g_main_loop_new(context, FALSE);
    g_autoptr(GSource) timeout = g_timeout_source_new_seconds(10);
    g_source_set_callback(timeout, io_timeout, NULL, NULL);
    g_source_attach(timeout, context);
    g_main_context_push_thread_default(context);
    for (guint destroy = 0; destroy < 2; destroy++) {
        GObject *editor = g_object_new(G_TYPE_OBJECT, NULL);
        g_autoptr(GCancellable) old = tio_quick_request_begin(editor);
        PresetIoResult io = {.loop = loop, .file = file, .guard = old};
        g_weak_ref_init(&io.editor, editor);
        tio_quick_preset_read_async(file, old, preset_io_done, &io);
        g_assert_false(io.done);
        g_autoptr(GCancellable) current = tio_quick_request_begin(editor);
        if (destroy) g_object_unref(editor);
        g_main_loop_run(loop);
        g_assert_true(io.done);
        g_assert_false(io.applied);
        g_assert_error(io.error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
        if (!destroy) {
            g_assert_true(tio_quick_request_current(editor, current));
            g_object_unref(editor);
        }
        g_assert_true(g_cancellable_is_cancelled(current));
        g_assert_null(g_weak_ref_get(&io.editor));
        g_weak_ref_clear(&io.editor);
        preset_io_clear(&io);
    }
    g_main_context_pop_thread_default(context);
    g_source_destroy(timeout);
    g_assert_cmpint(g_unlink(path), ==, 0);
    g_assert_cmpint(g_rmdir(directory), ==, 0);
}
static void request_lifetime(void)
{
    GObject *editor = g_object_new(G_TYPE_OBJECT, NULL);
    g_autoptr(GCancellable) old = tio_quick_request_begin(editor);
    g_assert_true(tio_quick_request_current(editor, old));
    g_autoptr(GCancellable) next = tio_quick_request_begin(editor);
    g_assert_true(g_cancellable_is_cancelled(old));
    g_assert_false(tio_quick_request_current(editor, old));
    g_assert_true(tio_quick_request_current(editor, next));
    /* Closing then reopening must not revive either old request. */
    tio_quick_request_cancel(editor);
    g_assert_true(g_cancellable_is_cancelled(next));
    g_autoptr(GCancellable) reopened = tio_quick_request_begin(editor);
    g_assert_false(tio_quick_request_current(editor, old));
    g_assert_false(tio_quick_request_current(editor, next));
    g_assert_true(tio_quick_request_current(editor, reopened));
    GWeakRef weak;
    g_weak_ref_init(&weak, editor);
    g_object_unref(editor);
    g_assert_null(g_weak_ref_get(&weak));
    g_assert_true(g_cancellable_is_cancelled(reopened));
    g_weak_ref_clear(&weak);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/quick-presets/roundtrip-atomic-validation", roundtrip);
    g_test_add_func("/settings/restore-default", settings_restore_default);
    g_test_add_func("/settings/restore-legacy-missing-key", settings_restore_legacy);
    g_test_add_func("/settings/restore-disabled-roundtrip", settings_restore_disabled_roundtrip);
    g_test_add_func("/settings/tabs-roundtrip", settings_tabs_roundtrip);
    g_test_add_func("/quick-presets/async-roundtrip-defaults", async_roundtrip);
    g_test_add_func("/quick-presets/async-exact-byte-boundary", async_byte_boundary);
    g_test_add_func("/quick-presets/async-errors-cancellation-pathless", async_failures);
    g_test_add_func("/quick-presets/request-lifetime", request_lifetime);
    g_test_add_func("/quick-presets/pending-request-lifetime", pending_request_lifetime);
    return g_test_run();
}
