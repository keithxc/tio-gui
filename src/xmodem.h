/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef TIO_XMODEM_H
#define TIO_XMODEM_H
#include <stddef.h>
#include <stdint.h>

/* Clean-room, allocation-free, transport-independent engine. All calls on one
 * thread. The host supplies monotonic milliseconds and bounded file callbacks.
 * No operating system, GLib, serial-port or socket dependency. The host must
 * enforce an overall session timeout as well as the output-write bound. */
typedef enum {
    TIO_XMODEM_CRC = 0, TIO_XMODEM_CHECKSUM = 3, TIO_XMODEM_1K = 4
} TioXmodemMode;
typedef enum {
    TIO_XMODEM_RUNNING, TIO_XMODEM_DONE, TIO_XMODEM_CANCELLED,
    TIO_XMODEM_TIMEOUT, TIO_XMODEM_INVALID, TIO_XMODEM_IO_ERROR,
    TIO_XMODEM_LENGTH_ERROR, TIO_XMODEM_LIMIT
} TioXmodemResult;
typedef struct {
    TioXmodemMode mode;
    int receive;
    uint32_t timeout_ms;       /* 10..60000; sender frame/ACK wire budget; receiver
                               * interbyte inactivity. Unframed noise cannot
                               * extend it. EOT retries use at most 500 ms;
                               * receiver linger is twice that, never extended. */
    unsigned max_retries;     /* 1..100, per block/handshake */
    uint64_t max_bytes;        /* nonzero transfer/file bound */
    int known_receive_size;   /* never infer a binary length from trailing SUBs */
    uint64_t receive_size;    /* exact length agreed out of band */
} TioXmodemOptions;
/* read fills <=capacity bytes; zero means EOF, negative means error. Short
 * reads are allowed. write must consume the entire block or return nonzero. */
typedef int (*TioXmodemRead)(void *, uint8_t *, size_t);
typedef int (*TioXmodemWrite)(void *, const uint8_t *, size_t);
typedef struct {
    TioXmodemOptions options;
    TioXmodemRead read;
    TioXmodemWrite write;
    void *user;
    TioXmodemResult result;
    uint8_t output[1029], input[1029], previous[1024];
    size_t output_size, output_offset, input_size, input_need, previous_size;
    uint64_t deadline, transferred, blocks;
    unsigned retries, state, can_count;
    uint8_t sequence;
} TioXmodem;
int tio_xmodem_init(TioXmodem *, const TioXmodemOptions *,
                    TioXmodemRead, TioXmodemWrite, void *, uint64_t now_ms);
/* Drain output before feeding another byte or calling tick. The host may
 * write partially, calling consume for the exact count written. It must also
 * enforce a finite output-write deadline (a blocked peer cannot stop time). */
const uint8_t *tio_xmodem_output(const TioXmodem *, size_t *size);
void tio_xmodem_consume(TioXmodem *, size_t size);
void tio_xmodem_feed(TioXmodem *, uint8_t byte, uint64_t now_ms);
void tio_xmodem_tick(TioXmodem *, uint64_t now_ms);
/* EOF is successful only after an EOT was ACKed; every other EOF is failure. */
void tio_xmodem_end_input(TioXmodem *);
void tio_xmodem_cancel(TioXmodem *);
const char *tio_xmodem_result_string(TioXmodemResult);
uint16_t tio_xmodem_crc(const uint8_t *, size_t);
#endif
