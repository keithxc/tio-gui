/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include "plugin.h"
#include <glib/gstdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/resource.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <linux/audit.h>
#include <sys/syscall.h>
#include <stddef.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include "plugin_job.h"
/* The syscall numbers below must match the native audit architecture. Reject
 * unreviewed ABIs at build time rather than running plugins without a filter. */
#if defined(__x86_64__) && !defined(__ILP32__)
#define PLUGIN_AUDIT_ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__) && defined(__AARCH64EL__) && !defined(__ILP32__)
#define PLUGIN_AUDIT_ARCH AUDIT_ARCH_AARCH64
#else
#error "Linux plugin sandbox supports only x86-64 and little-endian AArch64 LP64"
#endif

static void child_limits(gpointer data)
{
    (void)data;
    struct rlimit memory = {256 * 1024 * 1024, 256 * 1024 * 1024};
    struct rlimit cpu = {2, 2}, files = {0, 0}, core = {0, 0};
    if (setrlimit(RLIMIT_AS, &memory) || setrlimit(RLIMIT_CPU, &cpu) || setrlimit(RLIMIT_FSIZE, &files) || setrlimit(RLIMIT_CORE, &core)) _exit(126);
}
static const char lua_wrapper[] =
    "local f=assert(io.open('/source','rb')); local source=f:read('*a'); f:close()\n"
    "f=assert(io.open('/input','rb')); local input=f:read('*a'); f:close()\n"
    "local env={string=string,math=math,table=table,utf8=utf8,tonumber=tonumber,tostring=tostring,type=type,pairs=pairs,ipairs=ipairs,select=select,assert=assert,error=error,pcall=pcall,TIO_PLUGIN_API=1}\n"
    "assert(load(source,'plugin','t',env))()\n"
    "local output=assert(env.transform,'Define transform(input)')(input)\n"
    "assert(type(output)=='string','transform must return a string')\n"
    "io.write(output)\n";
static const char js_wrapper[] =
    "import * as std from 'std';\n"
    "const source=std.loadFile('/source'), input=std.loadFile('/input');\n"
    "const transform=new Function('TIO_PLUGIN_API',source+'\\n; return transform;')(1);\n"
    "const result=transform(input);\n"
    "if(result && typeof result.then==='function') throw new Error('API 1 requires a synchronous result');\n"
    "std.out.puts(typeof result==='string'?result:JSON.stringify(result));\n";
#define DENY_SYSCALL(n) BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K, (n), 0, 1), BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_ERRNO | EPERM)
static void worker(GTask *task, gpointer source_object, gpointer task_data, GCancellable *cancel)
{
    (void)source_object; Job *job = task_data;
    g_autoptr(GError) error = NULL;
    if (job_expired(job, cancel, &error)) { g_task_return_error(task, g_steal_pointer(&error)); return; }
    g_autofree gchar *bwrap = g_find_program_in_path("bwrap");
    g_autofree gchar *runtime = g_find_program_in_path(job->language ? "qjs" : "lua");
    if (!bwrap || !runtime) { g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Install bubblewrap and Lua 5.4 / QuickJS for analysis plugins"); return; }
    gchar *resolved_runtime = realpath(runtime, NULL);
    if (resolved_runtime) { g_free(runtime); runtime = resolved_runtime; }
    g_autofree gchar *directory = g_dir_make_tmp("tio-plugin-XXXXXX", &error);
    if (!directory) { g_task_return_error(task, g_steal_pointer(&error)); return; }
    /* A caller may use a short /proc/<pid>/fd alias for TMPDIR. Bubblewrap
     * cannot follow another process's fd directory after changing namespaces;
     * resolve our newly created private directory before constructing binds. */
    gchar *physical_directory = realpath(directory, NULL);
    if (!physical_directory) {
        int saved = errno;
        (void)g_rmdir(directory);
        g_task_return_new_error(task, G_IO_ERROR, (gint)g_io_error_from_errno(saved),
                                "Could not resolve plugin work directory: %s", g_strerror(saved));
        return;
    }
    g_free(directory); directory = physical_directory;
    g_autofree gchar *source = g_build_filename(directory, "source", NULL);
    g_autofree gchar *input = g_build_filename(directory, "input", NULL);
    g_autofree gchar *wrapper = g_build_filename(directory, "wrapper", NULL);
    g_autofree gchar *filter_path = g_build_filename(directory, "filter", NULL);
    g_autoptr(GSubprocess) process = NULL;
    g_autoptr(GString) output = g_string_new(NULL);
    struct sock_filter filter[] = {
        BPF_STMT(BPF_LD|BPF_W|BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K, PLUGIN_AUDIT_ARCH, 1, 0),
        BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD|BPF_W|BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP|BPF_JGE|BPF_K, 0x40000000, 0, 1),
        BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_KILL_PROCESS),
        DENY_SYSCALL(__NR_clone), DENY_SYSCALL(__NR_clone3),
#ifdef __NR_fork
        DENY_SYSCALL(__NR_fork),
#endif
#ifdef __NR_vfork
        DENY_SYSCALL(__NR_vfork),
#endif
#ifdef __NR_io_uring_setup
        DENY_SYSCALL(__NR_io_uring_setup), DENY_SYSCALL(__NR_io_uring_enter), DENY_SYSCALL(__NR_io_uring_register),
#endif
        DENY_SYSCALL(__NR_socket), DENY_SYSCALL(__NR_ptrace),
        DENY_SYSCALL(__NR_unshare), DENY_SYSCALL(__NR_setns), DENY_SYSCALL(__NR_mount), DENY_SYSCALL(__NR_umount2),
        BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_ALLOW),
    };
    if (!g_file_set_contents(source, job->source, -1, &error) || !g_file_set_contents(input, job->input, -1, &error) ||
        !g_file_set_contents(wrapper, job->language ? js_wrapper : lua_wrapper, -1, &error) ||
        !g_file_set_contents(filter_path, (const char *)filter, sizeof filter, &error)) goto done;
    {
        int fd = g_open(filter_path, O_RDONLY, 0);
        if (fd < 0) { g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_FAILED, "Could not prepare plugin sandbox"); goto done; }
        g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
        g_subprocess_launcher_set_child_setup(launcher, child_limits, NULL, NULL);
        g_subprocess_launcher_take_fd(launcher, fd, 3);
        g_autoptr(GPtrArray) argv = g_ptr_array_new();
        const char *base[] = {bwrap, "--unshare-all", "--die-with-parent", "--new-session", "--clearenv",
            "--ro-bind-try", "/nix/store", "/nix/store", "--ro-bind-try", "/usr", "/usr",
            "--ro-bind-try", "/bin", "/bin", "--ro-bind-try", "/lib", "/lib",
            "--ro-bind-try", "/lib64", "/lib64", "--ro-bind-try", "/etc/ld.so.cache", "/etc/ld.so.cache",
            "--dev", "/dev", "--proc", "/proc",
            "--tmpfs", "/tmp", "--remount-ro", "/tmp", "--chdir", "/tmp",
            "--ro-bind", source, "/source", "--ro-bind", input, "/input", "--ro-bind", wrapper, "/wrapper",
            "--seccomp", "3", runtime, NULL};
        for (guint i = 0; base[i]; ++i) g_ptr_array_add(argv, (gpointer)base[i]);
        if (job->language) { g_ptr_array_add(argv, "--memory-limit"); g_ptr_array_add(argv, "134217728"); g_ptr_array_add(argv, "--module"); }
        g_ptr_array_add(argv, "/wrapper"); g_ptr_array_add(argv, NULL);
        if (job_expired(job, cancel, &error)) goto done;
        process = g_subprocess_launcher_spawnv(launcher, (const gchar *const *)argv->pdata, &error);
    }
    if (!process) goto done;
    collect_output(process, job, cancel, output, NULL, &error);

done:
    g_unlink(source); g_unlink(input); g_unlink(wrapper); g_unlink(filter_path); g_rmdir(directory);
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
