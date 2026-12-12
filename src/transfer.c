/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#include "transfer.h"
#include <glib/gstdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include "transport_socket.h"
#include "xmodem_io.h"
struct _TioTransfer {
    guint refs, protocol;
    GSource *timer;
    GMainContext *context;
    int file_fd, stage_fd, stage_parent_fd;
    gchar *stage_name, *stage_path, *basename;
    gboolean receive, active, cancelled, success, keep_stage, stage_private, files_published;
    gchar *path, *status, *program;
    GSubprocess *process;
    GCancellable *cancel;
    gboolean xmodem;
    gint publication; /* atomic: OPEN -> CANCELLED or COMMITTING */
    gint64 session_deadline;
    TioXmodemOptions xoptions;
    gchar *socket_path;
    guint8 stderr_buffer[2048];
};
enum { PUBLICATION_OPEN, PUBLICATION_CANCELLED, PUBLICATION_COMMITTING };
#include "transfer_files.h"
static TioTransfer *ref(TioTransfer *t) { ++t->refs; return t; }
static void unref(TioTransfer *t)
{
    if (--t->refs) return;
    if (!t->xmodem) cleanup_files(t);
    g_main_context_unref(t->context);
    g_clear_object(&t->process); g_clear_object(&t->cancel);
    g_free(t->path); g_free(t->status); g_free(t->program); g_free(t->socket_path); g_free(t);
}
static void status(TioTransfer *t, const char *text) { g_free(t->status); t->status = g_strdup(text); }
static void finish(TioTransfer *t)
{
    t->active = FALSE;
    if (!t->xmodem) cleanup_files(t);
    if (t->timer) { g_source_destroy(t->timer); g_source_unref(t->timer); t->timer = NULL; }
    g_cancellable_cancel(t->cancel);
}
void tio_transfer_cancel(TioTransfer *t)
{
    if (!t || !t->active || t->cancelled) return;
    if (t->xmodem && !g_atomic_int_compare_and_exchange(&t->publication,
            PUBLICATION_OPEN, PUBLICATION_CANCELLED) &&
            g_atomic_int_get(&t->publication) == PUBLICATION_COMMITTING) return;
    t->cancelled = TRUE; status(t, "Transfer cancelled; check the peer before resuming commands");
    g_cancellable_cancel(t->cancel);
    if (t->process) g_subprocess_force_exit(t->process);
}
void tio_transfer_free(TioTransfer *t) { if (t) { tio_transfer_cancel(t); unref(t); } }
static gboolean timeout(gpointer data)
{
    TioTransfer *t = data;
    if (!t->active || t->cancelled) return G_SOURCE_REMOVE;
    g_autofree gchar *last = g_strdup(t->status);
    tio_transfer_cancel(t);
    /* Publication has won the cancellation race. Its actual result must stay
     * authoritative even if the session timer fires before ready is dispatched. */
    if (!t->cancelled) return G_SOURCE_REMOVE;
    g_autofree gchar *message = g_strdup_printf("Transfer timed out; check the peer before resuming commands. Last status: %s", last);
    status(t, message);
    return G_SOURCE_REMOVE;
}
static void exited(GObject *source, GAsyncResult *result, gpointer data)
{
    TioTransfer *t = data;
    g_autoptr(GError) error = NULL;
    gboolean ok = g_subprocess_wait_finish(G_SUBPROCESS(source), result, &error);
    t->success = ok && !t->cancelled && g_subprocess_get_successful(t->process);
    if (t->success && !publish_files(t, &error)) {
        t->success = FALSE; t->keep_stage = TRUE;
        g_prefix_error(&error, "Received files retained in %s%s. ",
            t->stage_path ? "" : "destination subdirectory ",
            t->stage_path ? t->stage_path : t->stage_name);
    }
    if (!t->cancelled) {
        if (t->success) status(t, "Transfer completed");
        else if (error) status(t, error->message);
        else { g_autofree gchar *message = g_strdup_printf("Transfer failed: %s", t->status); status(t, message); }
    }
    finish(t); unref(t);
}
static void read_stderr(TioTransfer *t);
static void stderr_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    TioTransfer *t = data;
    gssize length = g_input_stream_read_finish(G_INPUT_STREAM(source), result, NULL);
    if (length > 0) {
        if (t->active && !t->cancelled) {
            g_autofree gchar *valid = g_utf8_make_valid((char *)t->stderr_buffer, length);
            status(t, valid);
        }
        if (t->active && !t->cancelled) read_stderr(t);
    }
    unref(t);
}
static void read_stderr(TioTransfer *t)
{
    g_input_stream_read_async(g_subprocess_get_stderr_pipe(t->process), t->stderr_buffer,
        sizeof t->stderr_buffer, G_PRIORITY_DEFAULT, t->cancel, stderr_ready, ref(t));
}
/* Only this worker touches XMODEM file/staging fields. The initiating context
 * owns status/active/cancelled and retains a reference until xmodem_ready.
 * In particular free/cancel cannot close descriptors beneath a blocked file IO. */
static void xmodem_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    TioTransfer *t = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GSocketClient) client = g_socket_client_new();
    g_autoptr(GSocketAddress) address = g_unix_socket_address_new(t->socket_path);
    g_autoptr(GSocketConnection) connection = NULL;
    int file = -1;
    gboolean ok = FALSE;
    if (g_cancellable_set_error_if_cancelled(cancel, &error) || !prepare_files(t, t->path, &error)) goto done;
    if (t->receive) {
        file = openat(t->stage_fd, "received.bin", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (file < 0) { files_error(&error, "Cannot create XMODEM receive file"); goto done; }
    } else {
        struct stat info;
        if (fstat(t->file_fd, &info)) { files_error(&error, "Cannot inspect XMODEM source"); goto done; }
        if (info.st_size < 0 || (guint64)info.st_size > t->xoptions.max_bytes) {
            g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, "XMODEM source exceeds transfer size limit"); goto done;
        }
        file = t->file_fd;
    }
    g_socket_client_set_timeout(client, 5);
    connection = g_socket_client_connect(client, G_SOCKET_CONNECTABLE(address), cancel, &error);
    if (!connection || !tio_xmodem_run(g_socket_connection_get_socket(connection), file, &t->xoptions, cancel, &error)) goto done;
    if (t->receive) {
        int result = close(file); file = -1;
        if (result) { files_error(&error, "Cannot close XMODEM receive file"); goto done; }
    }
    if (g_get_monotonic_time() >= t->session_deadline) {
        g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, "Transfer timed out before publication"); goto done;
    }
    /* Nonblocking commit gate shared with initiating-context cancel/free.
     * Beyond this point publication/cleanup is worker-owned and cannot be
     * rolled back by cancellation. Never report a published file as cancelled. */
    if (!g_atomic_int_compare_and_exchange(&t->publication,
            PUBLICATION_OPEN, PUBLICATION_COMMITTING)) {
        g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Transfer cancelled before publication"); goto done;
    }
    ok = publish_files(t, &error);
    if (!ok) {
        t->keep_stage = TRUE;
        g_prefix_error(&error, "Received files retained in %s%s. ",
            t->stage_path ? "" : "destination subdirectory ", t->stage_path ? t->stage_path : t->stage_name);
    }
done:
    if (t->receive && file >= 0) close(file);
    cleanup_files(t);
    if (ok) g_task_return_boolean(task, TRUE);
    else {
        if (!error) g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_FAILED, "XMODEM failed");
        g_task_return_error(task, g_steal_pointer(&error));
    }
}
static void xmodem_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    TioTransfer *t = data;
    g_autoptr(GError) error = NULL;
    gboolean ok = g_task_propagate_boolean(G_TASK(result), &error);
    t->success = ok && !t->cancelled;
    if (!t->cancelled) {
        if (!ok) status(t, error->message);
        else if (t->receive && !t->xoptions.known_receive_size)
            status(t, "Transfer completed; XMODEM padding preserved (original length unknown)");
        else status(t, "Transfer completed");
    }
    finish(t); unref(t);
}
static void connected(GObject *source, GAsyncResult *result, gpointer data)
{
    TioTransfer *t = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GSocketConnection) connection = g_socket_client_connect_finish(G_SOCKET_CLIENT(source), result, &error);
    if (!connection || t->cancelled) {
        if (!t->cancelled) status(t, error->message);
        finish(t); unref(t); return;
    }
    int fd = g_socket_get_fd(g_socket_connection_get_socket(connection));
    int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) < 0) {
        status(t, "Could not prepare transfer stream"); finish(t); unref(t); return;
    }
    int input = dup(fd), output = dup(fd);
    if (input < 0 || output < 0) {
        if (input >= 0) close(input);
        if (output >= 0) close(output);
        status(t, "Could not duplicate transfer stream"); finish(t); unref(t); return;
    }
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDERR_PIPE);
    g_subprocess_launcher_take_stdin_fd(launcher, input);
    g_subprocess_launcher_take_stdout_fd(launcher, output);
    int stage = fcntl(t->stage_fd, F_DUPFD_CLOEXEC, 5);
    int file = t->receive ? -1 : fcntl(t->file_fd, F_DUPFD_CLOEXEC, 5);
    if (stage < 0 || (!t->receive && file < 0)) {
        if (stage >= 0) close(stage);
        if (file >= 0) close(file);
        status(t, "Could not prepare transfer files"); finish(t); unref(t); return;
    }
    g_subprocess_launcher_take_fd(launcher, stage, 4);
    if (!t->receive) g_subprocess_launcher_take_fd(launcher, file, 3);
    g_subprocess_launcher_set_child_setup(launcher, transfer_child_setup, NULL, NULL);
    const char *protocol[] = {NULL, "--ymodem", "--zmodem"};
    const char *argv[] = {t->program, protocol[t->protocol], "--binary", "--restricted", "--protect",
        "--verbose", "--", t->basename, NULL};
    if (t->receive) argv[7] = NULL;
    t->process = g_subprocess_launcher_spawnv(launcher, argv, &error);
    if (!t->process) { status(t, error->message); finish(t); }
    else {
        status(t, "Transfer running; start the matching protocol on the peer");
        read_stderr(t);
        g_subprocess_wait_async(t->process, NULL, exited, ref(t));
    }
    unref(t);
}
TioTransfer *tio_transfer_start(const char *socket_path, const char *path,
                              guint protocol, gboolean receive, guint timeout_seconds,
                              GError **error)
{
    return tio_transfer_start_with_options(socket_path, path, protocol, receive, timeout_seconds, NULL, error);
}
TioTransfer *tio_transfer_start_with_options(const char *socket_path, const char *path,
    guint protocol, gboolean receive, guint timeout_seconds,
    const TioTransferXmodemOptions *options, GError **error)
{
    gboolean xmodem = protocol == 0 || protocol == 3 || protocol == 4;
    if (!tio_transport_socket_path_valid(socket_path) || protocol > 4 || !path || !g_path_is_absolute(path) || !timeout_seconds || timeout_seconds > 86400 ||
        (options && (!xmodem || !options->max_bytes || options->block_timeout_ms < 10 || options->block_timeout_ms > 60000 ||
        !options->max_retries || options->max_retries > 100 ||
        (options->known_receive_size && options->receive_size > options->max_bytes)))) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Invalid transfer options"); return NULL;
    }
    g_autofree gchar *program = xmodem ? NULL : g_find_program_in_path(receive ? "rz" : "sz");
    if (!xmodem && !program) { g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Install lrzsz to use YMODEM/ZMODEM transfers"); return NULL; }
    TioTransfer *t = g_new0(TioTransfer, 1);
    t->file_fd = t->stage_fd = t->stage_parent_fd = -1;
    t->context = g_main_context_ref_thread_default();
    t->basename = receive ? g_strdup("received.bin") : g_path_get_basename(path);
    t->refs = 1; t->active = TRUE; t->protocol = protocol; t->receive = receive;
    t->xmodem = xmodem;
    t->xoptions = (TioXmodemOptions){.mode=(TioXmodemMode)protocol, .receive=receive,
        .timeout_ms=options ? options->block_timeout_ms : 3000,
        .max_retries=options ? options->max_retries : 10,
        .max_bytes=options ? options->max_bytes : G_GUINT64_CONSTANT(1073741824),
        .known_receive_size=options && options->known_receive_size,
        .receive_size=options ? options->receive_size : 0};
    t->path = g_strdup(path); t->program = g_steal_pointer(&program);
    t->session_deadline = g_get_monotonic_time() + (gint64)timeout_seconds * G_TIME_SPAN_SECOND;
    if (!xmodem && !prepare_files(t, path, error)) { unref(t); return NULL; }
    t->cancel = g_cancellable_new(); status(t, "Connecting transfer stream…");
    t->timer = g_timeout_source_new_seconds(timeout_seconds);
    g_source_set_callback(t->timer, timeout, ref(t), (GDestroyNotify)unref);
    g_source_attach(t->timer, t->context);
    if (xmodem) {
        t->socket_path = g_strdup(socket_path);
        status(t, "XMODEM running; start the matching protocol on the peer");
        g_autoptr(GTask) task = g_task_new(NULL, t->cancel, xmodem_ready, ref(t));
        g_task_set_task_data(task, t, NULL);
        g_task_set_check_cancellable(task, FALSE);
        g_task_run_in_thread(task, xmodem_worker);
        return t;
    }
    g_autoptr(GSocketClient) client = g_socket_client_new();
    g_socket_client_set_timeout(client, 5);
    g_autoptr(GSocketAddress) address = g_unix_socket_address_new(socket_path);
    g_socket_client_connect_async(client, G_SOCKET_CONNECTABLE(address), t->cancel, connected, ref(t));
    return t;
}
gboolean tio_transfer_active(const TioTransfer *t) { return t && t->active; }
const char *tio_transfer_status(const TioTransfer *t) { return t ? t->status : ""; }
gboolean tio_transfer_success(const TioTransfer *t) { return t && t->success; }
