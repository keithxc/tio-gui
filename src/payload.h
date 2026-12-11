/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>

/* CRC IDs: 0 none, 1 CRC-8, 2 MODBUS, 3 ISO-HDLC, 4 Sum8, 5 XOR.
 * CRC is computed over payload before the optional line ending.
 * CRC-16/MODBUS and CRC-32/ISO-HDLC are appended least significant byte first. */
GByteArray *tio_payload_build(const char *text, gboolean hex, guint ending,
                             guint crc, GError **error);
gchar *tio_payload_preview(const GByteArray *bytes);

GByteArray *tio_payload_build_literal(const char *text, guint ending, guint crc, GError **error);
