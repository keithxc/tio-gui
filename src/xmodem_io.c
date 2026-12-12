/* SPDX-License-Identifier: GPL-3.0-only */
#include "xmodem_io.h"
#include <errno.h>
#include <unistd.h>

typedef struct { int file; GCancellable *cancel; } File;
static int read_file(void *user, uint8_t *bytes, size_t size)
{
    File *file = user;
    if (g_cancellable_is_cancelled(file->cancel)) return -1;
    ssize_t count;
    do { count = read(file->file, bytes, size); } while (count < 0 && errno == EINTR);
    return (int)count;
}
static int write_file(void *user, const uint8_t *bytes, size_t size)
{
    File *file = user;
    while (size) {
        if (g_cancellable_is_cancelled(file->cancel)) return -1;
        ssize_t count = write(file->file, bytes, size);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return -1;
        bytes += count; size -= (size_t)count;
    }
    return 0;
}
static uint64_t now_ms(void) { return (uint64_t)(g_get_monotonic_time() / 1000); }
static gboolean transient(const GError *error)
{
    return g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK) ||
        g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT);
}
static gboolean wait_socket(GSocket *socket, GIOCondition condition, GCancellable *cancel, GError **error)
{
    g_autoptr(GError) wait_error = NULL;
    if (g_socket_condition_timed_wait(socket, condition, 20000, cancel, &wait_error)) return TRUE;
    if (transient(wait_error)) return TRUE;
    g_propagate_error(error, g_steal_pointer(&wait_error)); return FALSE;
}
static gboolean flush(GSocket *socket, TioXmodem *x, GCancellable *cancel, GError **error)
{
    uint64_t until = now_ms() + x->options.timeout_ms;
    for (;;) {
        size_t size;
        const uint8_t *bytes = tio_xmodem_output(x, &size);
        if (!size) return TRUE;
        if (g_cancellable_set_error_if_cancelled(cancel, error)) return FALSE;
        if (now_ms() >= until) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, "XMODEM stream write timed out"); return FALSE;
        }
        g_autoptr(GError) send_error = NULL;
        gssize count = g_socket_send(socket, (const gchar *)bytes, size, cancel, &send_error);
        if (count > 0) { tio_xmodem_consume(x, (size_t)count); continue; }
        if (!transient(send_error)) {
            if (send_error) g_propagate_error(error, g_steal_pointer(&send_error));
            else g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CLOSED, "XMODEM stream closed during write");
            return FALSE;
        }
        if (!wait_socket(socket, G_IO_OUT, cancel, error)) return FALSE;
    }
}
gboolean tio_xmodem_run(GSocket *socket, int file, const TioXmodemOptions *options,
                         GCancellable *cancel, GError **error)
{
    File io = {file, cancel}; TioXmodem x;
    if (!tio_xmodem_init(&x, options, read_file, write_file, &io, now_ms())) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Invalid XMODEM options"); return FALSE;
    }
    g_socket_set_blocking(socket, FALSE);
    gboolean ok = TRUE;
    while (ok) {
        if (g_cancellable_is_cancelled(cancel)) { tio_xmodem_cancel(&x); break; }
        if (!flush(socket, &x, cancel, error)) { ok = FALSE; break; }
        if (x.result != TIO_XMODEM_RUNNING) break;
        tio_xmodem_tick(&x, now_ms());
        size_t size; tio_xmodem_output(&x, &size);
        if (size || x.result != TIO_XMODEM_RUNNING) continue;
        uint8_t byte;
        g_autoptr(GError) read_error = NULL;
        gssize count = g_socket_receive(socket, (gchar *)&byte, 1, cancel, &read_error);
        if (count > 0) tio_xmodem_feed(&x, byte, now_ms());
        else if (!count) { tio_xmodem_end_input(&x); break; }
        else if (transient(read_error)) ok = wait_socket(socket, G_IO_IN, cancel, error);
        else { g_propagate_error(error, g_steal_pointer(&read_error)); ok = FALSE; }
    }
    if (!ok || x.result != TIO_XMODEM_DONE) {
        /* Best effort CAN on a nonblocking socket, even after local cancellation.
         * Never wait for the peer or join a worker from the initiating context. */
        const gchar can[] = {24, 24};
        g_socket_send(socket, can, sizeof can, NULL, NULL);
        if (error && !*error) g_set_error_literal(error, G_IO_ERROR,
            x.result == TIO_XMODEM_CANCELLED ? G_IO_ERROR_CANCELLED : G_IO_ERROR_FAILED,
            tio_xmodem_result_string(x.result));
        return FALSE;
    }
    return TRUE;
}
