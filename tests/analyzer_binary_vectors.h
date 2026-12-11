/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "../src/analyzer_binary.h"
#include <stdio.h>
#include <stdlib.h>
/* Deliberately independent of assert.h: these checks also run with NDEBUG. */
#define binary_assert(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); abort(); \
} } while (0)
#include <string.h>
static void binary_vectors(void)
{
    const uint8_t request[] = {1,3,0,0,0,10,0xc5,0xcd};
    TioBinaryInspection r = tio_binary_inspect(request, sizeof request);
    binary_assert(r.plausible && r.crc_ok && (r.matches & TIO_CHECK_MODBUS));
    binary_assert(r.slave == 1 && r.function == 3 && r.payload_length == 4);
    uint8_t corrupt[8]; memcpy(corrupt, request, sizeof request); corrupt[7] ^= 1;
    r = tio_binary_inspect(corrupt, sizeof corrupt);
    binary_assert(r.plausible && !r.crc_ok && !(r.matches & TIO_CHECK_MODBUS));
    /* Same request but big-endian CRC must fail Modbus's LE convention. */
    corrupt[6] = 0xcd; corrupt[7] = 0xc5;
    binary_assert(!tio_binary_inspect(corrupt, 8).crc_ok);
    const uint8_t response[] = {1,3,2,0,42,0x39,0x9b};
    r = tio_binary_inspect(response, sizeof response); binary_assert(r.plausible && r.crc_ok);
    const uint8_t exception[] = {1,0x83,2,0xc0,0xf1};
    r = tio_binary_inspect(exception, sizeof exception); binary_assert(r.plausible && r.crc_ok);
    const uint8_t noise[] = {0xff,0xff,0xff,0xff,0xff};
    r = tio_binary_inspect(noise, sizeof noise); binary_assert(!r.plausible);
    /* CRC coincidence alone cannot identify Modbus. */
    uint8_t unknown[] = {1,0x7f,0,0,0};
    uint16_t crc = tio_inspect_crc(unknown, 3, false);
    unknown[3] = (uint8_t)crc; unknown[4] = (uint8_t)(crc >> 8);
    r = tio_binary_inspect(unknown, sizeof unknown); binary_assert(r.crc_ok && !r.plausible);
    for (size_t n = 0; n < 5; ++n) binary_assert(!tio_binary_inspect(request, n).plausible);
    r = tio_binary_inspect(NULL, 0); binary_assert(!r.matches && !r.plausible);
    binary_assert(tio_inspect_crc((const uint8_t *)"123456789", 9, false) == 0x4b37);
    binary_assert(tio_inspect_crc((const uint8_t *)"123456789", 9, true) == 0x29b1);
    const uint8_t ccitt[] = {'1','2','3','4','5','6','7','8','9',0x29,0xb1};
    binary_assert(tio_binary_inspect(ccitt, sizeof ccitt).matches & TIO_CHECK_CCITT);
    const uint8_t ccitt_le[] = {'1','2','3','4','5','6','7','8','9',0xb1,0x29};
    binary_assert(!(tio_binary_inspect(ccitt_le, sizeof ccitt_le).matches & TIO_CHECK_CCITT));
    const uint8_t lrc[] = {1,3,0,0,0,10,0xf2};
    r = tio_binary_inspect(lrc, sizeof lrc); binary_assert(r.matches & TIO_CHECK_LRC);
    const uint8_t xor[] = {1,3,0,0,0,10,8};
    binary_assert(tio_binary_inspect(xor, sizeof xor).matches & TIO_CHECK_XOR);
    const uint8_t ambiguous[] = {0,0};
    r = tio_binary_inspect(ambiguous, sizeof ambiguous);
    binary_assert(r.match_count == 2 && r.matches == (TIO_CHECK_LRC | TIO_CHECK_XOR));
    /* Structural errors remain noise even with a genuine checksum. */
    uint8_t bad_count[] = {1,3,3,0,42,0,0};
    crc = tio_inspect_crc(bad_count, 5, false); bad_count[5] = (uint8_t)crc; bad_count[6] = (uint8_t)(crc >> 8);
    r = tio_binary_inspect(bad_count, sizeof bad_count); binary_assert(!r.plausible && r.crc_ok);
    uint8_t oversized[257] = {1,6};
    binary_assert(!tio_binary_inspect(oversized, sizeof oversized).plausible);
    /* A zero body permits only single writes and mask writes. This independent
     * shape oracle checks every function and every RTU length, including empty
     * input, instead of merely exercising the parser under a sanitizer. */
    uint8_t sweep[256] = {1};
    for (unsigned f = 0; f < 256; ++f) for (size_t n = 0; n <= sizeof sweep; ++n) {
        sweep[1] = (uint8_t)f;
        r = tio_binary_inspect(sweep, n);
        bool expected = (n == 8 && (f == 5 || f == 6)) || (n == 10 && f == 22);
        binary_assert(r.plausible == expected);
        binary_assert(r.length == n && r.payload_length == (n >= 4 ? n - 4 : 0));
        binary_assert((r.matches & ~15u) == 0 && r.match_count <= 4);
        unsigned count = !!(r.matches & TIO_CHECK_MODBUS) + !!(r.matches & TIO_CHECK_CCITT)
                       + !!(r.matches & TIO_CHECK_LRC) + !!(r.matches & TIO_CHECK_XOR);
        binary_assert(r.match_count == count);
        binary_assert(r.crc_ok == !!(r.matches & TIO_CHECK_MODBUS));
        if (n < 2) binary_assert(!r.matches);
        if (n < 3) binary_assert(!(r.matches & (TIO_CHECK_MODBUS | TIO_CHECK_CCITT)));
        /* No supported shape accepts a reserved device address. */
        sweep[0] = 248;
        binary_assert(!tio_binary_inspect(sweep, n).plausible);
        sweep[0] = 1;
    }
    /* Positive variable-sized responses cover the upper RTU boundary and reject
     * odd register byte counts, zero counts and truncated/extended chunks. */
    uint8_t registers[256] = {1, 3};
    for (unsigned count = 0; count <= 251; ++count) {
        registers[2] = (uint8_t)count;
        size_t n = count + 5;
        r = tio_binary_inspect(registers, n);
        binary_assert(r.plausible == (count != 0 && count <= 250 && !(count & 1)));
        registers[0] = 0;
        binary_assert(!tio_binary_inspect(registers, n).plausible);
        registers[0] = 1;
    }
    uint8_t read[] = {1,3,0xff,0xff,0,1,0,0};
    binary_assert(tio_binary_inspect(read, sizeof read).plausible);
    read[5] = 2; /* address range overflows even though quantity is valid */
    binary_assert(!tio_binary_inspect(read, sizeof read).plausible);
}
