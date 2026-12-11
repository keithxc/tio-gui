/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gio/gio.h>
#include <string.h>
#define PLUGIN_LIMIT 65536
#define PLUGIN_MAX_JOBS 8
typedef struct { guint language; gchar *source, *input; gint64 deadline; } Job;
static gint outstanding_jobs;
static void job_free(gpointer data)
{
    Job *job = data; g_free(job->source); g_free(job->input); g_free(job);
    g_atomic_int_add(&outstanding_jobs, -1);
}
static gboolean job_expired(Job *job, GCancellable *cancel, GError **error)
{
    if (g_cancellable_set_error_if_cancelled(cancel, error)) return TRUE;
    if (g_get_monotonic_time() < job->deadline) return FALSE;
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, "Plugin exceeded its 2-second admission deadline");
    return TRUE;
}
static gboolean job_admit(GTask *task, guint language, const char *source, const char *input)
{
    if (language > 1 || !source || !input || strnlen(source, PLUGIN_LIMIT + 1) > PLUGIN_LIMIT ||
        strnlen(input, PLUGIN_LIMIT + 1) > PLUGIN_LIMIT ||
        !g_utf8_validate(source, -1, NULL) || !g_utf8_validate(input, -1, NULL)) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                                "Plugin source and input must be UTF-8 text up to 64 KiB"); return FALSE;
    }
    gint count;
    do {
        count = g_atomic_int_get(&outstanding_jobs);
        if (count >= PLUGIN_MAX_JOBS) {
            g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_BUSY, "Too many outstanding plugin jobs"); return FALSE;
        }
    } while (!g_atomic_int_compare_and_exchange(&outstanding_jobs, count, count + 1));
    Job *job = g_new0(Job, 1);
    job->deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    job->language = language; job->source = g_strdup(source); job->input = g_strdup(input);
    g_task_set_task_data(task, job, job_free); return TRUE;
}
static void child_waited(GObject *source, GAsyncResult *result, gpointer data)
{
    g_subprocess_wait_finish(G_SUBPROCESS(source), result, NULL); *(gboolean *)data = TRUE;
}
typedef gboolean (*PluginMonitor)(GSubprocess *, gboolean, GError **);
static void collect_output(GSubprocess *process, Job *job, GCancellable *cancel,
                           GString *output, PluginMonitor monitor, GError **error)
{
    GInputStream *streams[] = {g_subprocess_get_stdout_pipe(process), g_subprocess_get_stderr_pipe(process)};
    g_autoptr(GString) diagnostic = g_string_new(NULL);
    GString *buffers[] = {output, diagnostic};
    gboolean exited = FALSE, eof[2] = {FALSE, FALSE};
    g_autoptr(GMainContext) context = g_main_context_new();
    g_main_context_push_thread_default(context);
    g_subprocess_wait_async(process, NULL, child_waited, &exited);
    while (!*error) {
        g_main_context_iteration(context, FALSE);
        if (exited && eof[0] && eof[1]) break;
        if (job_expired(job, cancel, error) || (monitor && !monitor(process, exited, error))) break;
        gboolean progress = FALSE;
        for (guint i = 0; i < 2 && !*error; i++) {
            if (eof[i]) continue;
            gchar block[4096];
            gssize length = g_pollable_input_stream_read_nonblocking(G_POLLABLE_INPUT_STREAM(streams[i]),
                                                                      block, sizeof block, cancel, error);
            if (!length) { eof[i] = TRUE; progress = TRUE; }
            else if (length < 0) {
                if (g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)) g_clear_error(error);
            } else if (buffers[i]->len + (gsize)length > PLUGIN_LIMIT) {
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, "Plugin output or diagnostics exceeds 64 KiB");
            } else { g_string_append_len(buffers[i], block, length); progress = TRUE; }
        }
        if (!progress && !*error) g_usleep(1000);
    }
    if (*error && !exited) g_subprocess_force_exit(process);
    while (!exited) g_main_context_iteration(context, TRUE);
    g_main_context_pop_thread_default(context);
    if (!*error && !g_subprocess_get_successful(process)) {
        g_autofree gchar *valid = g_utf8_make_valid(diagnostic->str, MIN(diagnostic->len, 2048));
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Plugin failed: %s", valid);
    }
    if (!*error && (memchr(output->str, 0, output->len) || !g_utf8_validate(output->str, output->len, NULL)))
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Plugin output must be UTF-8 text without NUL bytes");
}
