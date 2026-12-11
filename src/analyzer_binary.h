/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Clean-room bitwise checks. Each candidate covers all bytes preceding its
 * own trailer: 2 bytes for CRC, 1 for LRC/XOR. No scanning for lucky substrings.
 * CCITT-FALSE: poly=1021 init=FFFF refin/refout=false xorout=0000, BE trailer.
 * MODBUS: reflected poly=A001 init=FFFF xorout=0000, LE trailer.
 * LRC: two's complement of the byte sum; XOR: XOR of the preceding bytes. */
enum { TIO_CHECK_MODBUS = 1, TIO_CHECK_CCITT = 2, TIO_CHECK_LRC = 4, TIO_CHECK_XOR = 8 };
typedef struct {
    unsigned matches, match_count;
    bool plausible, crc_ok;
    uint8_t slave, function;
    size_t length, payload_length;
    uint16_t crc_expected, crc_received;
} TioBinaryInspection;

static inline uint16_t tio_inspect_crc(const uint8_t *p, size_t n, bool ccitt)
{
    uint16_t crc = 0xffff;
    for (size_t i = 0; i < n; ++i) {
        crc ^= ccitt ? (uint16_t)p[i] << 8 : p[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = ccitt ? (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0))
                        : (uint16_t)((crc >> 1) ^ ((crc & 1) ? 0xa001 : 0));
    }
    return crc;
}
static inline unsigned tio_inspect_be16(const uint8_t *p) { return (unsigned)p[0] * 256 + p[1]; }

/* Conservative structural evidence, independent of CRC. Supported common RTU
 * request/response shapes only; unrecognized functions remain unclassified.
 * RX/TX is deliberately not used to guess master/slave roles. */
static inline bool tio_inspect_modbus_shape(const uint8_t *p, size_t n)
{
    if (n < 5 || n > 256 || p[0] > 247) return false;
    unsigned f = p[1], q;
    if (f & 0x80) {
        unsigned base = f & 0x7f;
        return p[0] != 0 && n == 5 && p[2] >= 1 && p[2] <= 11 && p[2] != 9 &&
            ((base >= 1 && base <= 6) || base == 15 || base == 16 || base == 22 || base == 23);
    }
    switch (f) {
    case 1: case 2: case 3: case 4:
        if (n == 8) {
            q = tio_inspect_be16(p + 4);
            if (p[0] && q && q <= (f <= 2 ? 2000u : 125u) &&
                tio_inspect_be16(p + 2) + q <= 65536) return true;
        }
        return p[0] && p[2] && n == (size_t)p[2] + 5 &&
            p[2] <= 250 && (f <= 2 || !(p[2] & 1));
    case 5:
        return n == 8 && p[5] == 0 && (p[4] == 0 || p[4] == 0xff);
    case 6: return n == 8;
    case 15: case 16:
        if (n < 8) return false;
        q = tio_inspect_be16(p + 4);
        if (!q || q > (f == 15 ? 1968u : 123u) || tio_inspect_be16(p + 2) + q > 65536) return false;
        if (n == 8) return p[0] != 0;
        return n >= 10 && p[6] == (f == 15 ? (q + 7) / 8 : q * 2) && n == (size_t)p[6] + 9;
    case 22: return n == 10;
    case 23:
        if (p[0] && p[2] && !(p[2] & 1) && p[2] <= 250 && n == (size_t)p[2] + 5) return true;
        if (!p[0] || n < 15) return false;
        q = tio_inspect_be16(p + 8);
        return q && q <= 121 && tio_inspect_be16(p + 4) >= 1 && tio_inspect_be16(p + 4) <= 125 &&
            tio_inspect_be16(p + 2) + tio_inspect_be16(p + 4) <= 65536 &&
            tio_inspect_be16(p + 6) + q <= 65536 && p[10] == q * 2 && n == (size_t)p[10] + 13;
    default: return false;
    }
}
static inline TioBinaryInspection tio_binary_inspect(const uint8_t *p, size_t n)
{
    TioBinaryInspection r = {0}; r.length = n;
    if (!p || !n) return r;
    r.slave = p[0];
    if (n >= 2) r.function = p[1];
    if (n >= 4) r.payload_length = n - 4; /* excludes slave, function, CRC */
    if (n >= 3) {
        r.crc_expected = tio_inspect_crc(p, n - 2, false);
        r.crc_received = (uint16_t)(p[n-2] | (unsigned)p[n-1] << 8);
        r.crc_ok = r.crc_expected == r.crc_received;
        if (r.crc_ok) r.matches |= TIO_CHECK_MODBUS;
        if (tio_inspect_crc(p, n - 2, true) == tio_inspect_be16(p + n - 2)) r.matches |= TIO_CHECK_CCITT;
    }
    if (n >= 2) {
        uint8_t sum = 0, xor = 0;
        for (size_t i = 0; i < n - 1; ++i) { sum = (uint8_t)(sum + p[i]); xor ^= p[i]; }
        if ((uint8_t)(0u - sum) == p[n-1]) r.matches |= TIO_CHECK_LRC;
        if (xor == p[n-1]) r.matches |= TIO_CHECK_XOR;
    }
    for (unsigned bits = r.matches; bits; bits >>= 1) r.match_count += bits & 1;
    r.plausible = tio_inspect_modbus_shape(p, n);
    return r;
}
