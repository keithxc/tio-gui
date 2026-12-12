/* SPDX-License-Identifier: GPL-3.0-only */
/* Native bridge + asynchronous transfer + raw PTY peer; no sz/rz or GTK needed.
 * Link src/{transfer,xmodem,xmodem_io,native_bridge}.c with gio-unix-2.0.
 * Linux also needs -lutil. Set TMPDIR to this run's short socket-safe test path. */
#define _GNU_SOURCE 1
#define _DEFAULT_SOURCE 1
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#include <util.h>
#else
#include <pty.h>
#endif
#include "native_bridge.h"
#include "transfer.h"
#include <glib/gstdio.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static int serial_fd = -1;
/* Serial boundary stub: the real native bridge connects its socket to a real
 * raw PTY. The independent peer runs across the PTY master in another thread. */
gboolean tio_native_idle(TioNativeSerial *serial) { (void)serial; return TRUE; }
gboolean tio_native_send(TioNativeSerial *serial, GBytes *bytes, GError **error)
{
    (void)serial;
    gsize size; const guint8 *data = g_bytes_get_data(bytes, &size);
    while (size) {
        ssize_t count = write(serial_fd, data, size);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "PTY serial write failed"); return FALSE;
        }
        size -= (size_t)count; data += count;
    }
    return TRUE;
}
enum { NORMAL, RETRY, PEER_CANCEL, LOCAL_CANCEL, FREE_ACTIVE, STALL, OVERALL_TIMEOUT, BAD_PADDING };
typedef struct {
    int fd, mode, receive, behavior;
    gint ready;
    guint8 payload[1401];
    size_t length;
} Peer;
static void read_exact(int fd, void *buffer, size_t size)
{
    guint8 *bytes = buffer;
    gint64 until = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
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
        send_bytes(p->fd, frame, size);
        if (p->behavior == BAD_PADDING && offset + block >= p->length) {
            g_assert_cmpint(byte(p->fd), ==, 24); g_assert_cmpint(byte(p->fd), ==, 24); return;
        }
        g_assert_cmpint(byte(p->fd), ==, 6);
        if (sequence == 1 && p->behavior == RETRY) {
            send_bytes(p->fd, frame, size); g_assert_cmpint(byte(p->fd), ==, 6);
        }
    }
    send_byte(p->fd, 4); g_assert_cmpint(byte(p->fd), ==, 6);
    if (p->behavior == RETRY) { send_byte(p->fd, 4); g_assert_cmpint(byte(p->fd), ==, 6); }
}
static void peer_receive(Peer *p)
{
    send_byte(p->fd, p->mode == 3 ? 21 : 'C');
    size_t block = p->mode == 4 ? 1024 : 128;
    guint8 expected[1029], actual[1029]; unsigned sequence = 1;
    for (size_t offset = 0; offset < p->length; offset += block, ++sequence) {
        size_t size = packet(p, expected, sequence, offset);
        read_exact(p->fd, actual, size); g_assert_cmpmem(actual, size, expected, size);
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
    else if (p->behavior <= RETRY || p->behavior == BAD_PADDING) { if (p->receive) peer_send(p); else peer_receive(p); }
    return NULL;
}
static void pump(TioNativeBridge *bridge)
{
    while (g_main_context_iteration(NULL, FALSE)) {}
    guint8 bytes[4096]; ssize_t size;
    while ((size = read(serial_fd, bytes, sizeof bytes)) > 0)
        g_assert_true(tio_native_bridge_receive(bridge, bytes, (gsize)size, NULL));
    g_assert_true(tio_native_bridge_tick(bridge, NULL));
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
    TioNativeBridge *bridge = tio_native_bridge_new((TioNativeSerial *)1, NULL); g_assert_nonnull(bridge);
    TioTransferXmodemOptions options = {.known_receive_size=known, .receive_size=length,
        .max_bytes=1048576, .block_timeout_ms=150, .max_retries=3};
    if (behavior == OVERALL_TIMEOUT) options.max_retries = 100;
    if (behavior == BAD_PADDING) options.receive_size = length - 2;
    gint64 start = g_get_monotonic_time();
    TioTransfer *transfer = tio_transfer_start_with_options(tio_native_bridge_path(bridge),
        receive ? target : source, (guint)mode, receive,
        behavior == OVERALL_TIMEOUT ? 1 : 5, &options, NULL);
    g_assert_nonnull(transfer);
    g_assert_cmpint(g_get_monotonic_time() - start, <, 100000);
    GThread *thread = g_thread_new("raw-xmodem-peer", peer_thread, &p);
    gint64 until = g_get_monotonic_time() + 8 * G_TIME_SPAN_SECOND;
    unsigned iterations = 0;
    while (tio_transfer_active(transfer)) {
        g_assert_cmpint(g_get_monotonic_time(), <, until);
        if (g_atomic_int_get(&p.ready) && iterations > 10 && (behavior == LOCAL_CANCEL || behavior == FREE_ACTIVE)) {
            gint64 before = g_get_monotonic_time();
            if (behavior == FREE_ACTIVE) {
                tio_transfer_free(transfer); transfer = NULL;
            } else tio_transfer_cancel(transfer);
            g_assert_cmpint(g_get_monotonic_time() - before, <, 100000);
        }
        pump(bridge); ++iterations;
    }
    g_thread_join(thread);
    if (transfer) {
        g_assert_cmpint(tio_transfer_success(transfer), ==, behavior <= RETRY);
        if (behavior == STALL || behavior == OVERALL_TIMEOUT)
            g_assert_nonnull(strstr(tio_transfer_status(transfer), "timed out"));
        if (behavior == BAD_PADDING) g_assert_nonnull(strstr(tio_transfer_status(transfer), "padding mismatch"));
        tio_transfer_free(transfer);
    }
    /* The worker owns cleanup after free. Pump until its socket EOF is visible;
     * this is an observed teardown barrier, not a fixed sleep or thread join. */
    while (!tio_native_bridge_drained(bridge)) {
        g_assert_cmpint(g_get_monotonic_time(), <, until); pump(bridge);
    }
    for (unsigned i = 0; i < 5; ++i) pump(bridge);
    g_assert_cmpuint(iterations, >, 0);
    g_autofree gchar *received = g_build_filename(target, "received.bin", NULL);
    if (receive && behavior <= RETRY) {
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
    return 0;
}
