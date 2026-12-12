/* SPDX-License-Identifier: GPL-3.0-only */
/* cc -std=c11 -Isrc tests/xmodem_test.c src/xmodem.c -o <run>/work/xmodem-test */
#include "xmodem.h"
#ifdef NDEBUG
#undef NDEBUG /* The standalone test must exercise assertions in Release too. */
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct { uint8_t data[40000]; size_t size, offset; int error; } File;
static int read_data(void *user, uint8_t *bytes, size_t size)
{
    File *f = user;
    if (f->error) return -1;
    if (size > 7) size = 7; /* short reads must still produce full frames */
    if (size > f->size - f->offset) size = f->size - f->offset;
    memcpy(bytes, f->data + f->offset, size); f->offset += size;
    return (int)size;
}
static int write_data(void *user, const uint8_t *bytes, size_t size)
{
    File *f = user;
    if (f->error) return -1;
    assert(size <= sizeof f->data - f->size);
    memcpy(f->data + f->size, bytes, size); f->size += size; return 0;
}
/* Independent bit-division reference, deliberately different from the engine. */
static uint16_t peer_crc(const uint8_t *bytes, size_t size)
{
    unsigned crc = 0;
    for (size_t i = 0; i < size; ++i) {
        unsigned value = bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            unsigned high = crc & 0x8000;
            crc = ((crc << 1) & 65535) | ((value >> 7) & 1);
            value <<= 1;
            if (high) crc ^= 0x1021;
        }
    }
    for (unsigned bit = 0; bit < 16; ++bit) {
        unsigned high = crc & 0x8000; crc = (crc << 1) & 65535;
        if (high) crc ^= 0x1021;
    }
    return (uint16_t)crc;
}
static TioXmodemOptions options(int mode, int receive)
{
    return (TioXmodemOptions){.mode=(TioXmodemMode)mode, .receive=receive,
        .timeout_ms=20, .max_retries=3, .max_bytes=40000};
}
static void init(TioXmodem *x, TioXmodemOptions o, File *f)
{
    assert(tio_xmodem_init(x, &o, read_data, write_data, f, 0));
}
static size_t take(TioXmodem *x, uint8_t *out)
{
    size_t size; const uint8_t *bytes = tio_xmodem_output(x, &size);
    if (out) memcpy(out, bytes, size);
    /* Exercise transport partial writes and do not reset the retransmit frame. */
    if (size) { tio_xmodem_consume(x, 1); tio_xmodem_consume(x, size - 1); }
    return size;
}
static size_t frame(uint8_t *out, int mode, uint8_t seq, const uint8_t *data, size_t used)
{
    size_t block = mode == 4 ? 1024 : 128;
    out[0] = mode == 4 ? 2 : 1; out[1] = seq; out[2] = (uint8_t)~seq;
    memset(out + 3, 26, block); memcpy(out + 3, data, used);
    if (mode == 3) {
        unsigned sum = 0;
        for (size_t i = 0; i < block; ++i) sum += out[3 + i];
        out[block + 3] = (uint8_t)sum; return block + 4;
    }
    uint16_t crc = peer_crc(out + 3, block);
    out[block + 3] = (uint8_t)(crc >> 8); out[block + 4] = (uint8_t)crc;
    return block + 5;
}
static void feed(TioXmodem *x, const uint8_t *data, size_t size, uint64_t now)
{
    for (size_t i = 0; i < size; ++i) tio_xmodem_feed(x, data[i], now);
}
static void roundtrip(int mode, size_t length, int known)
{
    File source = {.size=length}, target = {0};
    for (size_t i = 0; i < length; ++i) source.data[i] = (uint8_t)(i * 29);
    /* Both bytes are legitimate, including SUB at the very end. */
    if (length > 1) source.data[length - 2] = 0;
    if (length) source.data[length - 1] = 26;
    TioXmodem send, receive;
    TioXmodemOptions ro = options(mode, 1);
    ro.known_receive_size = known; ro.receive_size = length;
    init(&send, options(mode, 0), &source); init(&receive, ro, &target);
    uint8_t packet[1029]; uint64_t now = 0;
    while (send.result == TIO_XMODEM_RUNNING || receive.result == TIO_XMODEM_RUNNING) {
        size_t size = take(&receive, packet); feed(&send, packet, size, now);
        size = take(&send, packet); feed(&receive, packet, size, now);
        tio_xmodem_tick(&send, now); tio_xmodem_tick(&receive, now);
        assert(++now < 2000);
    }
    assert(send.result == TIO_XMODEM_DONE && receive.result == TIO_XMODEM_DONE);
    size_t block = mode == 4 ? 1024 : 128;
    assert(target.size == (known ? length : (length + block - 1) / block * block));
    assert(!memcmp(source.data, target.data, length));
    for (size_t i = length; i < target.size; ++i) assert(target.data[i] == 26);
}
static void raw_receive(int mode)
{
    File target = {0}; TioXmodem x; uint8_t packet[1029], reply[1029];
    init(&x, options(mode, 1), &target);
    assert(take(&x, reply) == 1 && reply[0] == (mode == 3 ? 21 : 'C'));
    const uint8_t data[] = {0, 24, 24, 26};
    size_t size = frame(packet, mode, 1, data, sizeof data);
    packet[2] ^= 1; feed(&x, packet, size, 1); /* corrupt sequence complement */
    assert(take(&x, reply) == 1 && reply[0] == 21 && target.size == 0);
    packet[2] ^= 1;
    packet[size - 1] ^= 1; feed(&x, packet, size, 1);
    assert(take(&x, reply) == 1 && reply[0] == 21 && target.size == 0);
    packet[size - 1] ^= 1; feed(&x, packet, size, 2);
    assert(take(&x, reply) == 1 && reply[0] == 6);
    size_t saved = target.size;
    feed(&x, packet, size, 3); /* lost ACK: duplicate must not write twice */
    assert(take(&x, reply) == 1 && reply[0] == 6 && target.size == saved);
    packet[3] ^= 1; /* a valid but changed retransmit is not the same block */
    uint8_t changed[] = {1, 24, 24, 26}; size = frame(packet, mode, 1, changed, sizeof changed);
    feed(&x, packet, size, 4); assert(x.result == TIO_XMODEM_INVALID);
}
static void raw_send(int mode)
{
    File source = {.size=1, .data={26}}; TioXmodem x;
    uint8_t packet[1029], expected[1029], retry_packet[1029];
    init(&x, options(mode, 0), &source);
    tio_xmodem_feed(&x, mode == 3 ? 'C' : 21, 0);
    assert(take(&x, packet) == 0); /* modes never silently downgrade */
    tio_xmodem_feed(&x, mode == 3 ? 21 : 'C', 1);
    size_t size = take(&x, packet), need = frame(expected, mode, 1, source.data, 1);
    assert(size == need && !memcmp(packet, expected, size));
    tio_xmodem_feed(&x, 21, 2); assert(take(&x, retry_packet) == size);
    assert(!memcmp(packet, retry_packet, size));
    tio_xmodem_tick(&x, 22); assert(take(&x, retry_packet) == size);
    assert(!memcmp(packet, retry_packet, size));
    tio_xmodem_feed(&x, 6, 23); assert(take(&x, packet) == 1 && packet[0] == 4);
    tio_xmodem_feed(&x, 21, 24); assert(take(&x, packet) == 1 && packet[0] == 4);
    tio_xmodem_feed(&x, 6, 25); assert(x.result == TIO_XMODEM_DONE);
}
static void failures(void)
{
    File file = {0}; TioXmodem x; uint8_t bytes[1029], reply[1029];
    init(&x, options(0, 0), &file);
    for (uint64_t now = 20; now <= 80; now += 20) tio_xmodem_tick(&x, now);
    assert(x.result == TIO_XMODEM_TIMEOUT);
    assert(take(&x, reply) == 2 && reply[0] == 24 && reply[1] == 24);
    init(&x, options(0, 1), &file); take(&x, NULL);
    tio_xmodem_feed(&x, 24, 1); tio_xmodem_feed(&x, 'x', 2); tio_xmodem_feed(&x, 24, 3);
    assert(x.result == TIO_XMODEM_RUNNING);
    tio_xmodem_feed(&x, 24, 4); assert(x.result == TIO_XMODEM_CANCELLED);
    init(&x, options(0, 1), &file); take(&x, NULL);
    tio_xmodem_feed(&x, 1, 1); tio_xmodem_feed(&x, 1, 2); tio_xmodem_tick(&x, 21);
    assert(take(&x, reply) == 0); /* inactivity starts at the last byte */
    tio_xmodem_tick(&x, 22);
    assert(take(&x, reply) == 1 && reply[0] == 21);
    tio_xmodem_cancel(&x); assert(x.result == TIO_XMODEM_CANCELLED);
    TioXmodemOptions o = options(0, 1); o.known_receive_size = 1; o.receive_size = 3;
    init(&x, o, &file); take(&x, NULL); tio_xmodem_feed(&x, 4, 1);
    assert(x.result == TIO_XMODEM_LENGTH_ERROR);
    init(&x, o, &file); take(&x, NULL);
    const uint8_t payload[] = {1, 2, 26, 0};
    size_t size = frame(bytes, 0, 1, payload, sizeof payload); feed(&x, bytes, size, 1);
    assert(x.result == TIO_XMODEM_LENGTH_ERROR && file.size == 0);
    o = options(0, 1); o.max_bytes = 100;
    init(&x, o, &file); take(&x, NULL);
    size = frame(bytes, 0, 1, payload, sizeof payload); feed(&x, bytes, size, 1);
    assert(x.result == TIO_XMODEM_LIMIT);
    o = options(0, 1); init(&x, o, &file); take(&x, NULL);
    size = frame(bytes, 0, 0, payload, sizeof payload); feed(&x, bytes, size, 1);
    assert(x.result == TIO_XMODEM_INVALID); /* block zero is not a startup duplicate */
    file.error = 1; init(&x, options(0, 0), &file); tio_xmodem_feed(&x, 'C', 1);
    assert(x.result == TIO_XMODEM_IO_ERROR);
    init(&x, options(0, 1), &file); take(&x, NULL);
    size = frame(bytes, 0, 1, payload, sizeof payload); feed(&x, bytes, size, 1);
    assert(x.result == TIO_XMODEM_IO_ERROR); file.error = 0;
    init(&x, options(0, 1), &file); take(&x, NULL); tio_xmodem_feed(&x, 4, 1); take(&x, NULL);
    tio_xmodem_feed(&x, 4, 30); assert(take(&x, reply) == 1 && reply[0] == 6);
    tio_xmodem_tick(&x, 41); assert(x.result == TIO_XMODEM_DONE); /* EOT ACK loss */
    init(&x, options(0, 1), &file); take(&x, NULL); tio_xmodem_end_input(&x);
    assert(x.result == TIO_XMODEM_IO_ERROR);
    init(&x, options(0, 1), &file); take(&x, NULL); tio_xmodem_feed(&x, 4, 1); take(&x, NULL);
    tio_xmodem_end_input(&x); assert(x.result == TIO_XMODEM_DONE);
    o.timeout_ms = 0; assert(!tio_xmodem_init(&x, &o, read_data, write_data, &file, 0));
}
static void pacing(void)
{
    File file = {0}; TioXmodem x; uint8_t packet[1029], reply[1029];
    size_t size = frame(packet, 4, 1, (const uint8_t *)"slow", 4);
    init(&x, options(4, 1), &file); take(&x, NULL);
    uint64_t now = 0;
    for (size_t i = 0; i < size; ++i) {
        now += 2; /* 1029 bytes take 2058 ms; each gap is below 20 ms. */
        tio_xmodem_tick(&x, now);
        assert(x.result == TIO_XMODEM_RUNNING && take(&x, NULL) == 0);
        tio_xmodem_feed(&x, packet[i], now);
    }
    assert(take(&x, reply) == 1 && reply[0] == 6 && file.size == 1024);
    feed(&x, packet, size, ++now); /* dropped ACK: identical frame, one write */
    assert(take(&x, reply) == 1 && reply[0] == 6 && file.size == 1024);
    /* Stop mid-frame, then inject unframed noise. Neither can stall forever. */
    tio_xmodem_feed(&x, 2, ++now);
    for (unsigned retry = 0; retry <= x.options.max_retries; ++retry) {
        now += 20; tio_xmodem_tick(&x, now); take(&x, NULL);
        tio_xmodem_feed(&x, 'x', now + 1);
    }
    assert(x.result == TIO_XMODEM_TIMEOUT);

    for (int duplicate = 0; duplicate <= 1; ++duplicate) {
        TioXmodemOptions o = options(4, 1); o.timeout_ms = 3000;
        init(&x, o, &file); take(&x, NULL);
        tio_xmodem_feed(&x, 4, 1); assert(take(&x, reply) == 1 && reply[0] == 6);
        if (duplicate) {
            tio_xmodem_feed(&x, 4, 2051); assert(take(&x, reply) == 1 && reply[0] == 6);
        }
        tio_xmodem_tick(&x, 4000); assert(x.result == TIO_XMODEM_RUNNING);
        tio_xmodem_tick(&x, 4001); assert(x.result == TIO_XMODEM_DONE);
    }
    file.size = file.offset = 0;
    for (int delayed_ack = 0; delayed_ack <= 1; ++delayed_ack) {
        TioXmodemOptions o = options(4, 0); o.timeout_ms = 3000; /* production default */
        init(&x, o, &file); tio_xmodem_feed(&x, 'C', 0);
        assert(take(&x, reply) == 1 && reply[0] == 4);
        for (uint64_t now = 1; now <= 1000; ++now) {
            tio_xmodem_tick(&x, now);
            assert(x.result == TIO_XMODEM_RUNNING && take(&x, NULL) == 0);
        }
        if (delayed_ack) {
            tio_xmodem_feed(&x, 6, 1000); assert(x.result == TIO_XMODEM_DONE);
        } else {
            tio_xmodem_tick(&x, 1999); assert(take(&x, NULL) == 0);
            tio_xmodem_tick(&x, 2000);
            assert(take(&x, reply) == 1 && reply[0] == 4);
            tio_xmodem_feed(&x, 6, 2001); assert(x.result == TIO_XMODEM_DONE);
        }
    }
}
int main(void)
{
    assert(tio_xmodem_crc((const uint8_t *)"123456789", 9) == 0x31c3);
    assert(peer_crc((const uint8_t *)"123456789", 9) == 0x31c3);
    int modes[] = {0, 3, 4};
    size_t lengths[] = {0, 1, 127, 128, 129, 1023, 1024, 1025, 32769};
    for (size_t m = 0; m < 3; ++m) {
        raw_receive(modes[m]); raw_send(modes[m]);
        for (size_t i = 0; i < sizeof lengths / sizeof *lengths; ++i)
            for (int known = 0; known <= 1; ++known) roundtrip(modes[m], lengths[i], known);
    }
    failures(); pacing(); puts("PASS XMODEM portable core: raw packets, 54 transfers, slow interbyte, linger, retries, timeout, cancel, padding, sequence wrap");
    return 0;
}
