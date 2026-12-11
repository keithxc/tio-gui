/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include "plugin.h"
#include <glib/gstdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/resource.h>
#include <libproc.h>
#include <mach-o/dyld.h>
#include <sys/stat.h>
#include "plugin_macos_paths.h"
#include <stddef.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include "plugin_job.h"
static void child_limits(gpointer data)
{
    (void)data;
    /* Darwin rejects RLIMIT_AS/DATA reductions; the parent monitors RSS below. */
    struct rlimit cpu = {2, 2}, files = {0, 0}, core = {0, 0};
    if (setrlimit(RLIMIT_CPU, &cpu) || setrlimit(RLIMIT_FSIZE, &files) || setrlimit(RLIMIT_CORE, &core)) _exit(126);
}
static const char lua_wrapper[] =
    "local f=assert(io.open(arg[1],'rb')); local source=f:read('*a'); f:close()\n"
    "f=assert(io.open(arg[2],'rb')); local input=f:read('*a'); f:close()\n"
    "local env={string=string,math=math,table=table,utf8=utf8,tonumber=tonumber,tostring=tostring,type=type,pairs=pairs,ipairs=ipairs,select=select,assert=assert,error=error,pcall=pcall,TIO_PLUGIN_API=1}\n"
    "assert(load(source,'plugin','t',env))()\n"
    "local output=assert(env.transform,'Define transform(input)')(input)\n"
    "assert(type(output)=='string','transform must return a string')\n"
    "io.write(output)\n";
static const char js_wrapper[] =
    "import * as std from 'std';\n"
    "const source=std.loadFile(scriptArgs[1]), input=std.loadFile(scriptArgs[2]);\n"
    "const transform=new Function('TIO_PLUGIN_API',source+'\\n; return transform;')(1);\n"
    "const result=transform(input);\n"
    "if(result && typeof result.then==='function') throw new Error('API 1 requires a synchronous result');\n"
    "std.out.puts(typeof result==='string'?result:JSON.stringify(result));\n";
static gboolean monitor_memory(GSubprocess *process, gboolean exited, GError **error)
{
    if (exited) return TRUE;
    const char *identifier = g_subprocess_get_identifier(process);
    if (!identifier) return TRUE; /* GLib has already reaped the child. */
    gchar *end = NULL; gint64 value = g_ascii_strtoll(identifier, &end, 10);
    if (!end || *end || value <= 0 || value > G_MAXINT) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Invalid plugin process identifier"); return FALSE;
    }
    struct proc_taskinfo info;
    errno = 0;
    int count = proc_pidinfo((int)value, PROC_PIDTASKINFO, 0, &info, sizeof info);
    if (count != sizeof info) {
        if (errno == ESRCH || !g_subprocess_get_identifier(process)) return TRUE;
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Could not monitor plugin memory"); return FALSE;
    }
    if (info.pti_resident_size <= 256 * 1024 * 1024) return TRUE;
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, "Plugin exceeded its resident memory limit"); return FALSE;
}
static void worker(GTask *task, gpointer source_object, gpointer task_data, GCancellable *cancel)
{
    (void)source_object; Job *job = task_data;
    g_autoptr(GError) error = NULL;
    if (job_expired(job, cancel, &error)) { g_task_return_error(task, g_steal_pointer(&error)); return; }
    g_autofree gchar *bwrap = g_strdup("/usr/bin/sandbox-exec");
    g_autofree gchar *executable_dir = plugin_executable_dir();
    g_autofree gchar *manifest = executable_dir ? g_build_filename(executable_dir, "..", "Resources", "BUILD-DEPENDENCIES.json", NULL) : NULL;
    gboolean packaged = manifest && g_file_test(manifest, G_FILE_TEST_IS_REGULAR);
    g_autofree gchar *runtime = plugin_runtime(job->language, executable_dir, packaged);
    g_autofree gchar *runtime_root = runtime ? plugin_runtime_root(runtime, packaged) : NULL;
    g_autofree gchar *lua_runner = executable_dir ? g_build_filename(executable_dir, "tio-plugin-lua", NULL) : NULL;
    if (!runtime || !runtime_root || (!job->language && !g_file_test(lua_runner, G_FILE_TEST_IS_EXECUTABLE))) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
            "Verified Lua / QuickJS runtime or bounded Lua runner is missing"); return;
    }
    g_autofree gchar *directory = g_dir_make_tmp("tio-plugin-XXXXXX", &error);
    if (!directory) { g_task_return_error(task, g_steal_pointer(&error)); return; }
    char *resolved_directory = realpath(directory, NULL);
    if (resolved_directory) { g_free(directory); directory = resolved_directory; }
    g_autofree gchar *source = g_build_filename(directory, "source", NULL);
    g_autofree gchar *input = g_build_filename(directory, "input", NULL);
    g_autofree gchar *wrapper = g_build_filename(directory, "wrapper", NULL);
    g_autoptr(GSubprocess) process = NULL;
    g_autoptr(GString) output = g_string_new(NULL);
    if (!g_file_set_contents(source, job->source, -1, &error) || !g_file_set_contents(input, job->input, -1, &error) ||
        !g_file_set_contents(wrapper, job->language ? js_wrapper : lua_wrapper, -1, &error)) goto done;
    {
        /* sandbox parameters quote paths, including spaces, independently of policy text. */
        g_autofree gchar *job_arg = g_strdup_printf("JOB=%s", directory);
        g_autofree gchar *app_arg = g_strdup_printf("APP=%s", runtime_root);
        const char *profile = "(version 1)(deny default)(allow process-exec)(allow process-info*)(allow sysctl-read)"
            "(allow file-read-metadata)(allow file-read* (literal \"/\") (subpath (param \"JOB\")) (subpath (param \"APP\"))"
            "(subpath \"/System\") (subpath \"/usr/lib\") (literal \"/dev/null\") (literal \"/dev/urandom\"))"
            "(allow file-write-data (literal \"/dev/null\"))";
        g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
        const gchar *environment[] = {"LANG=C.UTF-8", "LC_ALL=C.UTF-8", "TZ=UTC", NULL};
        g_subprocess_launcher_set_environ(launcher, (gchar **)environment);
        g_subprocess_launcher_set_child_setup(launcher, child_limits, NULL, NULL);
        g_subprocess_launcher_set_cwd(launcher, directory);
        g_autoptr(GString) policy = g_string_new(profile);
        g_autoptr(GPtrArray) argv = g_ptr_array_new_with_free_func(g_free);
#define ARG(s) g_ptr_array_add(argv, g_strdup(s))
        ARG(bwrap); ARG("-D"); ARG(job_arg); ARG("-D"); ARG(app_arg);
        if (packaged) {
            g_autofree gchar *frameworks = g_canonicalize_filename("../Frameworks", executable_dir);
            g_autofree gchar *parameter = g_strdup_printf("FRAMEWORKS=%s", frameworks);
            ARG("-D"); ARG(parameter);
            g_string_append(policy, "(allow file-read* (subpath (param \"FRAMEWORKS\")))");
        } else {
            const char *brew_prefix = g_str_has_prefix(runtime_root, "/opt/homebrew/Cellar/") ? "/opt/homebrew" :
                g_str_has_prefix(runtime_root, "/usr/local/Cellar/") ? "/usr/local" : NULL;
            if (brew_prefix) {
                const char *formulae[] = {"readline", "ncurses"};
                for (guint i = 0; i < G_N_ELEMENTS(formulae); i++) {
                    g_autofree gchar *root = plugin_brew_dependency(brew_prefix, formulae[i]);
                    if (!root) continue;
                    g_autofree gchar *parameter = g_strdup_printf("BREW%u=%s", i, root);
                    ARG("-D"); ARG(parameter);
                    g_string_append_printf(policy, "(allow file-read* (subpath (param \"BREW%u\")))", i);
                }
            }
            g_auto(GStrv) libraries = g_strsplit(g_getenv("TIO_PLUGIN_NIX_LIBS") ? g_getenv("TIO_PLUGIN_NIX_LIBS") : "", ":", -1);
            for (guint i = 0; libraries[i]; i++) {
                if (!*libraries[i]) continue;
                if (i >= 16 || !plugin_store_root(libraries[i])) {
                    g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Invalid plugin runtime dependency root"); goto done;
                }
                g_autofree gchar *parameter = g_strdup_printf("LIB%u=%s", i, libraries[i]);
                ARG("-D"); ARG(parameter);
                g_string_append_printf(policy, "(allow file-read* (subpath (param \"LIB%u\")))", i);
            }
        }
        if (!job->language) {
            g_autofree gchar *parameter = g_strdup_printf("HELPER=%s", lua_runner);
            ARG("-D"); ARG(parameter);
            g_string_append(policy, "(allow file-read* (literal (param \"HELPER\")))");
        }
        ARG("-p"); ARG(policy->str); ARG(job->language ? runtime : lua_runner);
        if (job->language) { ARG("--memory-limit"); ARG("134217728"); ARG("--module"); }
        ARG(wrapper); ARG(source); ARG(input); g_ptr_array_add(argv, NULL);
#undef ARG
        if (job_expired(job, cancel, &error)) goto done;
        process = g_subprocess_launcher_spawnv(launcher, (const char * const *)argv->pdata, &error);
    }
    if (!process) goto done;
    collect_output(process, job, cancel, output, monitor_memory, &error);

done:
    g_unlink(source); g_unlink(input); g_unlink(wrapper); g_rmdir(directory);
    if (error) g_task_return_error(task, g_steal_pointer(&error));
    else g_task_return_pointer(task, g_string_free(g_steal_pointer(&output), FALSE), g_free);
}
void tio_plugin_run_async(guint language, const char *source, const char *input,
                         GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    g_autoptr(GTask) task = g_task_new(NULL, cancel, callback, data);
    if (job_admit(task, language, source, input)) g_task_run_in_thread(task, worker);
}
gchar *tio_plugin_run_finish(GAsyncResult *result, GError **error) { return g_task_propagate_pointer(G_TASK(result), error); }
