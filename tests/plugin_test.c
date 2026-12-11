/* SPDX-License-Identifier: GPL-3.0-only */
#include "plugin.h"
#include <string.h>
#ifdef __APPLE__
#include <stdlib.h>
#include <mach-o/dyld.h>
#include "../src/plugin_macos_paths.h"
static void runtime_boundaries(void)
{
    g_assert_null(plugin_runtime_root("/Users/developer/bin/qjs", FALSE));
    g_assert_null(plugin_runtime_root("/nix/store/bin/qjs", FALSE));
    g_assert_false(plugin_store_root("/nix/store/"));
    g_assert_false(plugin_store_root("/nix/store/../store"));
    g_autofree gchar *bundle = plugin_runtime_root("/Applications/Tio.app/Contents/MacOS/qjs", TRUE);
    g_assert_cmpstr(bundle, ==, "/Applications/Tio.app/Contents/MacOS");
    g_autofree gchar *dir = plugin_executable_dir(); g_assert_nonnull(dir);
    g_assert_null(plugin_runtime(1, "/nonexistent/Contents/MacOS", TRUE));
    g_assert_null(plugin_brew_dependency("/nonexistent", "readline"));
}
#endif
typedef struct { gboolean done; gchar *text; GError *error; } Result;
static void completed(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source; Result *sink = data; sink->text = tio_plugin_run_finish(result, &sink->error); sink->done = TRUE;
}
static void check(guint language, const char *source, const char *expected)
{
    Result result = {0};
    tio_plugin_run_async(language, source, "temp=42", NULL, completed, &result);
    while (!result.done) g_main_context_iteration(NULL, TRUE);
    if (expected) {
        if (result.error) g_test_message("%s", result.error->message);
        g_assert_no_error(result.error); g_assert_cmpstr(result.text, ==, expected);
    } else { g_assert_nonnull(result.error); g_assert_null(result.text); }
    g_free(result.text); g_clear_error(&result.error);
}
static void transforms(void)
{
    check(0, "function transform(input) return input:upper() end", "TEMP=42");
    check(1, "function transform(input) { return {temperature:Number(input.split('=')[1]),api:TIO_PLUGIN_API}; }", "{\"temperature\":42,\"api\":1}");
    check(0, "function transform(input) return tostring(io) end", "nil");
    check(1, "function transform(input) {return input;} // final comment", "temp=42");
    check(1, "import('std').then(m=>m.err.puts('test diagnostic')); function transform(input){return input;}", "temp=42");
    check(1, "async function transform(){return 'not synchronous';}", NULL);
    check(1, "function transform(input) { while(true){} }", NULL);
    check(0, "function transform(input) return string.rep('a',70000) end", NULL);
    check(1, "function transform(input) { throw new Error('test failure'); }", NULL);
}
static void admission(void)
{
    Result results[9] = {{0}};
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    /* Ordinary jobs occupy slots until their result callbacks are dispatched. */
    for (guint i=0;i<9;i++)
        tio_plugin_run_async(1, "function transform(input){return input;}", "hello", i < 8 ? cancel : NULL, completed, &results[i]);
    g_cancellable_cancel(cancel);
    for (guint i=0;i<9;i++) {
        while (!results[i].done) g_main_context_iteration(NULL,TRUE);
        g_assert_nonnull(results[i].error); g_assert_null(results[i].text);
        if (i == 8) g_assert_error(results[i].error, G_IO_ERROR, G_IO_ERROR_BUSY);
        g_clear_error(&results[i].error);
    }
    g_autofree gchar *large = g_strnfill(65537, 'a');
    check(1, large, NULL);
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/plugin/transform-isolation-timeout-output", transforms);
    g_test_add_func("/plugin/admission-validation", admission);
#ifdef __APPLE__
    g_test_add_func("/plugin/runtime-boundaries", runtime_boundaries);
#endif
    return g_test_run();
}
