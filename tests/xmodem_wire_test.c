/* SPDX-License-Identifier: GPL-3.0-only */
/* Native bridge + asynchronous transfer + raw PTY peer; no sz/rz or GTK needed.
 * Link src/{transfer,xmodem,xmodem_io,native_bridge}.c with gio-unix-2.0.
 * Linux also needs -lutil. Set TMPDIR to this run's short socket-safe test path. */
#define _GNU_SOURCE 1
#define _DEFAULT_SOURCE 1
#ifdef NDEBUG
#undef NDEBUG
#endif
#ifdef G_DISABLE_ASSERT
#undef G_DISABLE_ASSERT
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#include <util.h>
#else
#include <pty.h>
#endif
#include "native_bridge.h"
#include "transfer.h"
#include "xmodem_io.h"
#include <glib/gstdio.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <termios.h>
#include <sys/socket.h>
#include <unistd.h>

static int serial_fd = -1;
/* Serial boundary stub: the real native bridge connects its socket to a real
 * raw PTY. The independent peer runs across the PTY master in another thread. */
gboolean tio_native_idle(TioNativeSerial *serial) { (void)serial; return TRUE; }
gboolean tio_native_send(TioNativeSerial *serial, GBytes *bytes, GError **error)
{
    (void)serial;
    gsize size; const guint8 *data = g_bytes_get_data(bytes, &size);
    const gint64 until = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    while (size) {
        if (g_get_monotonic_time() >= until) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, "PTY serial write timed out"); return FALSE;
        }
        ssize_t count = write(serial_fd, data, size);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            /* Darwin may not fit an entire 1K frame at once. The concurrent
             * peer drains it; wait within one absolute bound and resume from
             * the exact partial-write offset. This is only the PTY stub. */
            struct pollfd fd = {.fd=serial_fd, .events=POLLOUT};
            int result = poll(&fd, 1, 100);
            if (result < 0 && errno == EINTR) continue;
            if (result < 0) {
                int saved = errno;
                g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                    "PTY serial poll failed: %s", g_strerror(saved)); return FALSE;
            }
            if (result > 0 && (fd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
                g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "PTY serial poll disconnected"); return FALSE;
            }
            continue;
        }
        if (count <= 0) {
            int saved = count < 0 ? errno : EIO;
            g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved),
                "PTY serial write failed: %s", g_strerror(saved)); return FALSE;
        }
        size -= (size_t)count; data += count;
    }
    return TRUE;
}
enum { NORMAL, RETRY, PEER_CANCEL, LOCAL_CANCEL, FREE_ACTIVE, STALL, OVERALL_TIMEOUT,
    BAD_PADDING, SLOW_WIRE, SLOW_DRIP, LINGER_NORMAL, LINGER_RETRY,
    PUBLISHED_CANCEL, PUBLISHED_FREE, PUBLISHED_TIMEOUT };
static gboolean successful(int behavior)
{
    return behavior <= RETRY || behavior == SLOW_WIRE || behavior >= LINGER_NORMAL;
}
typedef struct {
    int fd, mode, receive, behavior;
    gint ready, finished;
    guint drip_bytes;
    gboolean abort_received;
    gint64 eot_time;
    guint8 payload[1401];
    size_t length;
} Peer;
static void read_exact(int fd, void *buffer, size_t size)
{
    guint8 *bytes = buffer;
    gint64 until = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (size) {
        g_assert_cmpint(g_get_monotonic_time(), <, until);
        struct pollfd pollfd = {.fd=fd, .events=POLLIN};
        int result = poll(&pollfd, 1, 100);
        if (result < 0 && errno == EINTR) continue;
        g_assert_cmpint(result, >=, 0);
        if (!result) continue;
        ssize_t count = read(fd, bytes, size);
        if (count < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        g_assert_cmpint(count, >, 0);
        bytes += count; size -= (size_t)count;
    }
}
static guint8 byte(int fd) { guint8 value; read_exact(fd, &value, 1); return value; }
static void send_bytes(int fd, const guint8 *bytes, size_t size)
{
    while (size) {
        /* Deliberate short wire writes exercise partial reads. */
        size_t chunk = size > 17 ? 17 : size;
        ssize_t count = write(fd, bytes, chunk);
        if (count < 0 && errno == EINTR) continue;
        g_assert_cmpint(count, >, 0);
        bytes += count; size -= (size_t)count;
    }
}
static void send_byte(int fd, guint8 value) { send_bytes(fd, &value, 1); }
static guint16 crc(const guint8 *bytes, size_t size)
{
    unsigned value = 0;
    for (size_t i = 0; i < size + 2; ++i) {
        unsigned bits = i < size ? bytes[i] : 0;
        for (unsigned b = 0; b < 8; ++b) {
            unsigned high = value & 0x8000;
            value = ((value << 1) & 65535) | ((bits >> 7) & 1); bits <<= 1;
            if (high) value ^= 0x1021;
        }
    }
    return (guint16)value;
}
static size_t packet(Peer *p, guint8 *out, unsigned sequence, size_t offset)
{
    size_t block = p->mode == 4 ? 1024 : 128;
    out[0] = p->mode == 4 ? 2 : 1; out[1] = (guint8)sequence; out[2] = (guint8)~sequence;
    size_t size = p->length - offset; if (size > block) size = block;
    memset(out + 3, 26, block); memcpy(out + 3, p->payload + offset, size);
    if (p->mode == 3) {
        unsigned sum = 0;
        for (size_t i = 0; i < block; ++i) sum += out[i + 3];
        out[block + 3] = (guint8)sum; return block + 4;
    }
    guint16 value = crc(out + 3, block);
    out[block + 3] = (guint8)(value >> 8); out[block + 4] = (guint8)value;
    return block + 5;
}
static void peer_send(Peer *p)
{
    g_assert_cmpint(byte(p->fd), ==, p->mode == 3 ? 21 : 'C');
    size_t block = p->mode == 4 ? 1024 : 128;
    guint8 frame[1029]; unsigned sequence = 1;
    for (size_t offset = 0; offset < p->length; offset += block, ++sequence) {
        size_t size = packet(p, frame, sequence, offset);
        if (sequence == 1 && p->behavior == RETRY) {
            frame[size - 1] ^= 1; send_bytes(p->fd, frame, size);
            g_assert_cmpint(byte(p->fd), ==, 21); frame[size - 1] ^= 1;
        }
        if (p->behavior == SLOW_WIRE || p->behavior == SLOW_DRIP) {
            for (size_t i = 0; i < size; ++i) {
                /* PTYs do not emulate baud. Pace explicitly below 9600 8N1. */
                send_byte(p->fd, frame[i]); g_usleep(p->behavior == SLOW_DRIP ? 10000 : 1200);
                if (p->behavior == SLOW_DRIP) {
                    ++p->drip_bytes;
                    /* Read abort concurrently with the incomplete frame. On
                     * Darwin, waiting until sending ends can fill the PTY and
                     * block CAN delivery, hiding the actual timeout result. */
                    struct pollfd fd = {.fd=p->fd, .events=POLLIN};
                    int result;
                    do { result = poll(&fd, 1, 0); } while (result < 0 && errno == EINTR);
                    g_assert_cmpint(result, >=, 0);
                    if (result > 0) {
                        g_assert_cmpint(byte(p->fd), ==, 24); g_assert_cmpint(byte(p->fd), ==, 24);
                        p->abort_received = TRUE;
                        send_byte(p->fd, frame[i + 1 < size ? i + 1 : i]); /* RX after worker close */
                        return;
                    }
                }
            }
        } else send_bytes(p->fd, frame, size);
        if (p->behavior == BAD_PADDING && offset + block >= p->length) {
            g_assert_cmpint(byte(p->fd), ==, 24); g_assert_cmpint(byte(p->fd), ==, 24); return;
        }
        g_assert_cmpint(byte(p->fd), ==, 6);
        if (sequence == 1 && p->behavior == RETRY) {
            send_bytes(p->fd, frame, size); g_assert_cmpint(byte(p->fd), ==, 6);
        }
    }
    p->eot_time = g_get_monotonic_time();
    send_byte(p->fd, 4); g_assert_cmpint(byte(p->fd), ==, 6);
    if (p->behavior == LINGER_RETRY) {
        g_usleep(2050000); /* ACK loss: retry EOT plus scheduling margin. */
        send_byte(p->fd, 4); g_assert_cmpint(byte(p->fd), ==, 6);
    }
    if (p->behavior == RETRY) { send_byte(p->fd, 4); g_assert_cmpint(byte(p->fd), ==, 6); }
}
static void peer_receive(Peer *p)
{
    send_byte(p->fd, p->mode == 3 ? 21 : 'C');
    size_t block = p->mode == 4 ? 1024 : 128;
    guint8 expected[1029], actual[1029]; unsigned sequence = 1;
    for (size_t offset = 0; offset < p->length; offset += block, ++sequence) {
        size_t size = packet(p, expected, sequence, offset);
        if (p->behavior == SLOW_WIRE) {
            for (size_t i = 0; i < size; ++i) { read_exact(p->fd, actual + i, 1); g_usleep(1200); }
        } else read_exact(p->fd, actual, size);
        g_assert_cmpmem(actual, size, expected, size);
        if (sequence == 1 && p->behavior == RETRY) {
            send_byte(p->fd, 21); read_exact(p->fd, actual, size);
            g_assert_cmpmem(actual, size, expected, size);
            /* Drop ACK: the sender must retry on its block deadline. */
            read_exact(p->fd, actual, size); g_assert_cmpmem(actual, size, expected, size);
        }
        send_byte(p->fd, 6);
    }
    g_assert_cmpint(byte(p->fd), ==, 4);
    if (p->behavior == RETRY) { send_byte(p->fd, 21); g_assert_cmpint(byte(p->fd), ==, 4); }
    send_byte(p->fd, 6);
}
static gpointer peer_thread(gpointer data)
{
    Peer *p = data;
    g_atomic_int_set(&p->ready, 1);
    if (p->behavior == PEER_CANCEL) { send_byte(p->fd, 24); send_byte(p->fd, 24); }
    else if (successful(p->behavior) || p->behavior == BAD_PADDING || p->behavior == SLOW_DRIP) {
        if (p->receive) peer_send(p); else peer_receive(p);
    }
    g_atomic_int_set(&p->finished, 1);
    return NULL;
}
static void pump(TioNativeBridge *bridge, TioTransfer *transfer)
{
    while (g_main_context_iteration(NULL, FALSE)) {}
    tio_native_bridge_transfer_state(bridge, tio_transfer_active(transfer));
    guint8 bytes[4096]; ssize_t size;
    g_autoptr(GError) error = NULL;
    while ((size = read(serial_fd, bytes, sizeof bytes)) > 0) {
        gboolean ok = tio_native_bridge_receive(bridge, bytes, (gsize)size, &error);
        g_assert_no_error(error); g_assert_true(ok);
    }
    gboolean ok = tio_native_bridge_tick(bridge, &error);
    if (!ok) {
        g_assert_nonnull(error); g_assert_true(tio_transfer_active(transfer));
        g_assert_true(tio_native_bridge_waiting_for_transfer(bridge));
        g_assert_false(tio_native_bridge_drained(bridge));
    } else g_assert_no_error(error);
    g_usleep(1000);
}
static void wire_case(int mode, int receive, int known, int behavior, size_t length)
{
    g_autofree gchar *dir = g_dir_make_tmp("xm-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_autofree gchar *source = g_build_filename(dir, "send.bin", NULL);
    g_autofree gchar *target = g_build_filename(dir, "receive", NULL);
    g_assert_cmpint(g_mkdir(target, 0700), ==, 0);
    Peer p = {.mode=mode, .receive=receive, .behavior=behavior, .length=length};
    for (size_t i = 0; i < p.length; ++i) p.payload[i] = (guint8)(i * 31);
    if (p.length > 1) p.payload[p.length - 2] = 0;
    if (p.length) p.payload[p.length - 1] = 26;
    g_assert_true(g_file_set_contents(source, (const gchar *)p.payload, (gssize)p.length, NULL));
    g_assert_cmpint(openpty(&p.fd, &serial_fd, NULL, NULL, NULL), ==, 0);
    struct termios attrs; g_assert_cmpint(tcgetattr(serial_fd, &attrs), ==, 0); cfmakeraw(&attrs);
    g_assert_cmpint(tcsetattr(serial_fd, TCSANOW, &attrs), ==, 0);
    g_assert_cmpint(fcntl(serial_fd, F_SETFL, O_NONBLOCK), ==, 0);
    g_autoptr(GError) error = NULL;
    TioNativeBridge *bridge = tio_native_bridge_new((TioNativeSerial *)1, &error);
    g_assert_no_error(error); g_assert_nonnull(bridge);
    TioTransferXmodemOptions options = {.known_receive_size=known, .receive_size=length,
        .max_bytes=1048576, .block_timeout_ms=150, .max_retries=3};
    if (behavior == OVERALL_TIMEOUT) options.max_retries = 100;
    if (behavior == SLOW_WIRE) options.block_timeout_ms = receive ? 1000 : 3000;
    if (behavior == LINGER_NORMAL || behavior == LINGER_RETRY) options.block_timeout_ms = 3000;
    if (behavior == SLOW_DRIP) { options.block_timeout_ms = 100; options.max_retries = 100; }
    if (behavior == BAD_PADDING) options.receive_size = length - 2;
    gint64 start = g_get_monotonic_time();
    TioTransfer *transfer = tio_transfer_start_with_options(tio_native_bridge_path(bridge),
        receive ? target : source, (guint)mode, receive,
        behavior == OVERALL_TIMEOUT || behavior == SLOW_DRIP || behavior == PUBLISHED_TIMEOUT ? 1 : 5,
        behavior == SLOW_WIRE && !receive ? NULL : &options, NULL);
    g_assert_nonnull(transfer);
    tio_native_bridge_transfer_state(bridge, TRUE);
    if (behavior == PUBLISHED_TIMEOUT) {
        GSource *timer = g_main_context_find_source_by_user_data(NULL, transfer);
        g_assert_nonnull(timer);
        /* When both are pending, force timeout ahead of the GTask callback. */
        g_source_set_priority(timer, G_PRIORITY_HIGH);
    }
    g_assert_cmpint(g_get_monotonic_time() - start, <, 100000);
    GThread *thread = g_thread_new("raw-xmodem-peer", peer_thread, &p);
    gint64 until = g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND;
    unsigned iterations = 0;
    gboolean publication_checked = FALSE;
    g_autofree gchar *received = g_build_filename(target, "received.bin", NULL);
    while (tio_transfer_active(transfer)) {
        g_assert_cmpint(g_get_monotonic_time(), <, until);
        if (g_atomic_int_get(&p.ready) && iterations > 10 && (behavior == LOCAL_CANCEL || behavior == FREE_ACTIVE)) {
            gint64 before = g_get_monotonic_time();
            if (behavior == FREE_ACTIVE) {
                tio_transfer_free(transfer); transfer = NULL;
            } else tio_transfer_cancel(transfer);
            g_assert_cmpint(g_get_monotonic_time() - before, <, 100000);
        }
        if (behavior >= PUBLISHED_CANCEL && !publication_checked && g_atomic_int_get(&p.finished)) {
            /* Freeze context dispatch, leaving worker completion pending. The
             * visible file proves publication won before cancel/free/timeout. */
            while (!g_file_test(received, G_FILE_TEST_IS_REGULAR)) {
                g_assert_cmpint(g_get_monotonic_time(), <, until); g_usleep(1000);
            }
            gint64 before = g_get_monotonic_time();
            if (behavior == PUBLISHED_FREE) { tio_transfer_free(transfer); transfer = NULL; }
            else if (behavior == PUBLISHED_CANCEL) {
                tio_transfer_cancel(transfer);
                g_assert_null(strstr(tio_transfer_status(transfer), "cancelled"));
            }
            g_assert_cmpint(g_get_monotonic_time() - before, <, 100000);
            if (behavior == PUBLISHED_TIMEOUT) {
                /* Let the session timer become ready before dispatch resumes. */
                while (g_get_monotonic_time() < start + 2300000) g_usleep(1000);
                g_assert_true(g_main_context_iteration(NULL, FALSE));
                g_assert_true(tio_transfer_active(transfer));
                g_assert_null(strstr(tio_transfer_status(transfer), "timed out"));
            }
            publication_checked = TRUE;
        }
        pump(bridge, transfer); ++iterations;
    }
    /* A peer may still be reading the final CAN/EOT ACK. Drain before joining
     * it, and keep servicing late RX until both teardown barriers are visible. */
    tio_native_bridge_transfer_state(bridge, FALSE);
    while (!tio_native_bridge_drained(bridge) || !g_atomic_int_get(&p.finished)) {
        g_assert_cmpint(g_get_monotonic_time(), <, until); pump(bridge, transfer);
    }
    g_thread_join(thread);
    if (behavior == SLOW_DRIP) {
        g_assert_true(p.abort_received);
        g_assert_cmpuint(p.drip_bytes, >, 0); g_assert_cmpuint(p.drip_bytes, <, 1029);
    }
    if (behavior == LINGER_NORMAL || behavior == LINGER_RETRY)
        g_assert_cmpint(g_get_monotonic_time() - p.eot_time, <, 4500000);
    if (transfer) {
        g_assert_cmpint(tio_transfer_success(transfer), ==, successful(behavior));
        if (behavior == STALL || behavior == OVERALL_TIMEOUT || behavior == SLOW_DRIP)
            g_assert_nonnull(strstr(tio_transfer_status(transfer), "timed out"));
        if (behavior == LOCAL_CANCEL || behavior == PEER_CANCEL)
            g_assert_nonnull(strstr(tio_transfer_status(transfer), "cancelled"));
        if (behavior == BAD_PADDING) g_assert_nonnull(strstr(tio_transfer_status(transfer), "padding mismatch"));
        tio_transfer_free(transfer); transfer = NULL;
    }
    /* The worker owns cleanup after free. Pump until its socket EOF is visible;
     * this is an observed teardown barrier, not a fixed sleep or thread join. */
    while (!tio_native_bridge_drained(bridge)) {
        g_assert_cmpint(g_get_monotonic_time(), <, until); pump(bridge, transfer);
    }
    for (unsigned i = 0; i < 5; ++i) pump(bridge, transfer);
    g_assert_cmpuint(iterations, >, 0);
    if (behavior >= PUBLISHED_CANCEL) g_assert_true(publication_checked);
    if (receive && successful(behavior)) {
        g_autofree gchar *data = NULL; gsize size;
        g_assert_true(g_file_get_contents(received, &data, &size, NULL));
        size_t block = mode == 4 ? 1024 : 128;
        size_t expected = known ? p.length : (p.length + block - 1) / block * block;
        g_assert_cmpuint(size, ==, expected); g_assert_cmpmem(data, p.length, p.payload, p.length);
        for (size_t i = p.length; i < size; ++i) g_assert_cmpint((guint8)data[i], ==, 26);
        g_assert_cmpint(g_unlink(received), ==, 0);
    }
    GDir *contents = g_dir_open(target, 0, NULL); g_assert_nonnull(contents);
    g_assert_null(g_dir_read_name(contents)); g_dir_close(contents); /* failed transfers publish nothing */
    tio_native_bridge_free(bridge); close(p.fd); close(serial_fd); serial_fd = -1;
    g_assert_cmpint(g_unlink(source), ==, 0); g_assert_cmpint(g_rmdir(target), ==, 0); g_assert_cmpint(g_rmdir(dir), ==, 0);
    g_print("PASS raw PTY mode=%d receive=%d known=%d behavior=%d length=%zu\n", mode, receive, known, behavior, length);
}
static void blocked_output(void)
{
    int fds[2]; g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM, 0, fds), ==, 0);
    g_autoptr(GSocket) socket = g_socket_new_from_fd(fds[0], NULL);
    g_assert_nonnull(socket); g_socket_set_blocking(socket, FALSE);
    char bytes[4096] = {0};
    for (;;) {
        g_autoptr(GError) error = NULL;
        if (g_socket_send(socket, bytes, sizeof bytes, NULL, &error) > 0) continue;
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK); break;
    }
    int file = open("/dev/null", O_WRONLY); g_assert_cmpint(file, >=, 0);
    TioXmodemOptions options = {.mode=TIO_XMODEM_1K, .receive=1,
        .timeout_ms=50, .max_retries=1, .max_bytes=1024};
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    g_autoptr(GError) error = NULL;
    gint64 before = g_get_monotonic_time();
    g_assert_false(tio_xmodem_run(socket, file, &options, cancel, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT);
    g_assert_cmpint(g_get_monotonic_time() - before, <, 250000);
    close(file); close(fds[1]);
    g_print("PASS blocked socket output bounded\n");
}
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    int modes[] = {0, 3, 4};
    for (size_t mode = 0; mode < 3; ++mode) {
        for (int receive = 0; receive <= 1; ++receive) {
            wire_case(modes[mode], receive, 1, NORMAL, 1401);
            wire_case(modes[mode], receive, 1, RETRY, 1401);
            wire_case(modes[mode], receive, 1, NORMAL, 0);
            wire_case(modes[mode], receive, 1, PEER_CANCEL, 1401);
            wire_case(modes[mode], receive, 1, LOCAL_CANCEL, 1401);
            wire_case(modes[mode], receive, 1, FREE_ACTIVE, 1401);
            wire_case(modes[mode], receive, 1, STALL, 1401);
            wire_case(modes[mode], receive, 1, OVERALL_TIMEOUT, 1401);
        }
        wire_case(modes[mode], 1, 0, NORMAL, 1401);
        wire_case(modes[mode], 1, 1, BAD_PADDING, 1401);
    }
    wire_case(4, 1, 1, SLOW_WIRE, 1024);
    wire_case(4, 0, 1, SLOW_WIRE, 1024); /* default API's >1s wire budget */
    wire_case(4, 1, 1, SLOW_DRIP, 1024); /* progress cannot defeat session timeout */
    wire_case(4, 1, 1, LINGER_NORMAL, 0);
    wire_case(4, 1, 1, LINGER_RETRY, 0);
    wire_case(4, 1, 1, PUBLISHED_CANCEL, 128);
    wire_case(4, 1, 1, PUBLISHED_FREE, 128);
    wire_case(4, 1, 1, PUBLISHED_TIMEOUT, 128);
    blocked_output();
    return 0;
}
