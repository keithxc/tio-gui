/* SPDX-License-Identifier: GPL-3.0-only */
#include "xmodem.h"
#include <string.h>

enum { SOH = 1, STX = 2, EOT = 4, ACK = 6, NAK = 21, CAN = 24, SUB = 26 };
enum { HANDSHAKE, SEND_BLOCK, SEND_EOT, RECEIVE_BLOCK, RECEIVE_LINGER };
uint16_t tio_xmodem_crc(const uint8_t *bytes, size_t size)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < size; ++i) {
        crc ^= (uint16_t)((uint16_t)bytes[i] << 8);
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
    return crc;
}
static uint8_t checksum(const uint8_t *bytes, size_t size)
{
    unsigned sum = 0;
    for (size_t i = 0; i < size; ++i) sum += bytes[i];
    return (uint8_t)sum;
}
static int pending(const TioXmodem *x) { return x->output_size > x->output_offset; }
static void control(TioXmodem *x, uint8_t byte)
{
    x->output[0] = byte; x->output_size = 1; x->output_offset = 0;
}
static void fail(TioXmodem *x, TioXmodemResult result)
{
    x->result = result;
    x->output[0] = x->output[1] = CAN;
    x->output_offset = 0; x->output_size = 2;
}
static uint8_t request(const TioXmodem *x)
{
    return x->options.mode == TIO_XMODEM_CHECKSUM ? NAK : 'C';
}
static uint32_t control_timeout(const TioXmodem *x)
{
    /* rz waits for one second of quiet before ACKing EOT. An earlier retry
     * restarts that timer, so allow two seconds while retaining short explicit
     * timeouts for callers. Receiver linger spans two retries for margin. */
    return x->options.timeout_ms < 2000 ? x->options.timeout_ms : 2000;
}
static void deadline(TioXmodem *x, uint64_t now)
{
    x->deadline = now + (x->state == SEND_EOT ? control_timeout(x) : x->options.timeout_ms);
}
static int retry(TioXmodem *x, uint64_t now)
{
    if (++x->retries > x->options.max_retries) { fail(x, TIO_XMODEM_TIMEOUT); return 0; }
    deadline(x, now); return 1;
}
static void next_block(TioXmodem *x, uint64_t now)
{
    size_t block = x->options.mode == TIO_XMODEM_1K ? 1024 : 128;
    size_t used = 0;
    while (used < block) {
        int size = x->read(x->user, x->output + 3 + used, block - used);
        if (size < 0 || (size_t)size > block - used) { fail(x, TIO_XMODEM_IO_ERROR); return; }
        if (!size) break;
        used += (size_t)size;
    }
    if (!used) { x->state = SEND_EOT; control(x, EOT); deadline(x, now); return; }
    if (used > x->options.max_bytes - x->transferred) { fail(x, TIO_XMODEM_LIMIT); return; }
    x->transferred += used;
    memset(x->output + 3 + used, SUB, block - used);
    x->output[0] = block == 1024 ? STX : SOH;
    x->output[1] = x->sequence; x->output[2] = (uint8_t)~x->sequence;
    if (x->options.mode == TIO_XMODEM_CHECKSUM) {
        x->output[3 + block] = checksum(x->output + 3, block);
        x->output_size = block + 4;
    } else {
        uint16_t crc = tio_xmodem_crc(x->output + 3, block);
        x->output[3 + block] = (uint8_t)(crc >> 8);
        x->output[4 + block] = (uint8_t)crc;
        x->output_size = block + 5;
    }
    x->output_offset = 0; x->state = SEND_BLOCK; deadline(x, now);
}
int tio_xmodem_init(TioXmodem *x, const TioXmodemOptions *options,
                    TioXmodemRead read, TioXmodemWrite write, void *user, uint64_t now)
{
    if (!x || !options) return 0;
    memset(x, 0, sizeof *x); x->result = TIO_XMODEM_INVALID;
    if ((options->mode != TIO_XMODEM_CRC && options->mode != TIO_XMODEM_CHECKSUM && options->mode != TIO_XMODEM_1K) ||
        options->timeout_ms < 10 || options->timeout_ms > 60000 ||
        !options->max_retries || options->max_retries > 100 || !options->max_bytes ||
        (options->receive && !write) || (!options->receive && !read) ||
        (options->known_receive_size && options->receive_size > options->max_bytes)) return 0;
    x->options = *options; x->read = read; x->write = write; x->user = user;
    x->sequence = 1; x->result = TIO_XMODEM_RUNNING; deadline(x, now);
    if (options->receive) { x->state = RECEIVE_BLOCK; control(x, request(x)); }
    return 1;
}
const uint8_t *tio_xmodem_output(const TioXmodem *x, size_t *size)
{
    *size = x->output_size - x->output_offset;
    return x->output + x->output_offset;
}
void tio_xmodem_consume(TioXmodem *x, size_t size)
{
    if (size <= x->output_size - x->output_offset) x->output_offset += size;
}
static void received_block(TioXmodem *x, uint64_t now)
{
    size_t block = x->input[0] == STX ? 1024 : 128;
    const uint8_t *bytes = x->input + 3;
    int valid = (unsigned)x->input[1] + x->input[2] == 255;
    if (x->options.mode == TIO_XMODEM_CHECKSUM)
        valid = valid && checksum(bytes, block) == x->input[block + 3];
    else {
        uint16_t crc = tio_xmodem_crc(bytes, block);
        valid = valid && (uint8_t)(crc >> 8) == x->input[block + 3] && (uint8_t)crc == x->input[block + 4];
    }
    x->input_size = 0;
    if (!valid) { if (retry(x, now)) control(x, NAK); return; }
    if (x->blocks && x->input[1] == (uint8_t)(x->sequence - 1)) {
        if (x->previous_size != block || memcmp(bytes, x->previous, block)) { fail(x, TIO_XMODEM_INVALID); return; }
        if (retry(x, now)) control(x, ACK);
        return;
    }
    if (x->input[1] != x->sequence) { fail(x, TIO_XMODEM_INVALID); return; }
    size_t size = block;
    if (x->options.known_receive_size) {
        uint64_t remaining = x->options.receive_size - x->transferred;
        if (!remaining) { fail(x, TIO_XMODEM_LENGTH_ERROR); return; }
        if (remaining < size) size = (size_t)remaining;
        for (size_t i = size; i < block; ++i)
            if (bytes[i] != SUB) { fail(x, TIO_XMODEM_LENGTH_ERROR); return; }
    }
    if (size > x->options.max_bytes - x->transferred) { fail(x, TIO_XMODEM_LIMIT); return; }
    if (x->write(x->user, bytes, size)) { fail(x, TIO_XMODEM_IO_ERROR); return; }
    memcpy(x->previous, bytes, block); x->previous_size = block;
    x->transferred += size; ++x->blocks; ++x->sequence; x->retries = 0;
    control(x, ACK); deadline(x, now);
}
void tio_xmodem_feed(TioXmodem *x, uint8_t byte, uint64_t now)
{
    if (x->result != TIO_XMODEM_RUNNING || pending(x)) return;
    if (x->input_size) {
        x->input[x->input_size++] = byte;
        deadline(x, now);
        if (x->input_size == x->input_need) received_block(x, now);
        return;
    }
    if (byte == CAN) {
        if (++x->can_count == 2) fail(x, TIO_XMODEM_CANCELLED);
        return;
    }
    x->can_count = 0;
    if (x->state == HANDSHAKE) {
        if (byte == request(x)) { x->retries = 0; next_block(x, now); }
    } else if (x->state == SEND_BLOCK || x->state == SEND_EOT) {
        if (byte == ACK) {
            if (x->state == SEND_EOT) { x->result = TIO_XMODEM_DONE; return; }
            ++x->blocks; ++x->sequence; x->retries = 0; next_block(x, now);
        } else if (byte == NAK && retry(x, now)) x->output_offset = 0;
    } else if (x->state == RECEIVE_LINGER) {
        /* Absolute linger deadline: duplicated EOT never extends teardown. */
        if (byte == EOT) control(x, ACK);
    } else if (byte == SOH || (byte == STX && x->options.mode == TIO_XMODEM_1K)) {
        x->input[0] = byte; x->input_size = 1;
        deadline(x, now);
        x->input_need = (byte == STX ? 1024u : 128u) + (x->options.mode == TIO_XMODEM_CHECKSUM ? 4u : 5u);
    } else if (byte == EOT) {
        if (x->options.known_receive_size && x->transferred != x->options.receive_size) { fail(x, TIO_XMODEM_LENGTH_ERROR); return; }
        x->state = RECEIVE_LINGER; x->deadline = now + 2u * control_timeout(x); control(x, ACK);
    }
}
void tio_xmodem_tick(TioXmodem *x, uint64_t now)
{
    if (x->result != TIO_XMODEM_RUNNING || pending(x) || now < x->deadline) return;
    if (x->state == RECEIVE_LINGER) { x->result = TIO_XMODEM_DONE; return; }
    x->can_count = 0;
    if (!retry(x, now)) return;
    if (x->state == SEND_BLOCK || x->state == SEND_EOT) x->output_offset = 0;
    else if (x->state == RECEIVE_BLOCK) {
        /* A slow frame may span many timeouts, but a stalled partial frame
         * consumes a retry. Only frame bytes extend this inactivity deadline. */
        int partial = x->input_size != 0;
        x->input_size = 0; control(x, partial || x->blocks ? NAK : request(x));
    }
}
void tio_xmodem_cancel(TioXmodem *x) { if (x->result == TIO_XMODEM_RUNNING) fail(x, TIO_XMODEM_CANCELLED); }
void tio_xmodem_end_input(TioXmodem *x)
{
    if (x->result != TIO_XMODEM_RUNNING) return;
    if (x->state == RECEIVE_LINGER && !pending(x)) x->result = TIO_XMODEM_DONE;
    else fail(x, TIO_XMODEM_IO_ERROR);
}
const char *tio_xmodem_result_string(TioXmodemResult result)
{
    switch (result) {
    case TIO_XMODEM_RUNNING: return "XMODEM running";
    case TIO_XMODEM_DONE: return "XMODEM completed";
    case TIO_XMODEM_CANCELLED: return "XMODEM cancelled";
    case TIO_XMODEM_TIMEOUT: return "XMODEM retry limit / timed out";
    case TIO_XMODEM_INVALID: return "XMODEM invalid options or block sequence";
    case TIO_XMODEM_IO_ERROR: return "XMODEM file I/O failed";
    case TIO_XMODEM_LENGTH_ERROR: return "XMODEM known length or padding mismatch";
    case TIO_XMODEM_LIMIT: return "XMODEM transfer size limit exceeded";
    }
    return "XMODEM failed";
}
