/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gio/gio.h>
typedef struct _TioTransfer TioTransfer;
/* Protocol 0=XMODEM-CRC, 1=YMODEM, 2=ZMODEM, 3=XMODEM checksum,
 * 4=XMODEM-1K CRC. Receive path is an empty directory; XMODEM writes
 * received.bin. XMODEM needs no external executable. No shell is involved. */
TioTransfer *tio_transfer_start(const char *socket_path, const char *path,
                              guint protocol, gboolean receive, guint timeout_seconds,
                              GError **error);
typedef struct {
    gboolean known_receive_size;
    guint64 receive_size;
    guint64 max_bytes;
    guint block_timeout_ms;
    guint max_retries;
} TioTransferXmodemOptions;
/* Defaults: preserve all received bytes (including SUB padding), 1 GiB cap,
 * 3000 ms per frame/ACK attempt (practical for 1K at 9600 baud), ten retries.
 * Supply a baud-aware block_timeout_ms covering a whole wire frame and ACK for
 * slower links. Receive uses that value as interbyte inactivity, not total
 * frame duration. EOT/ACK retry time is capped at 500 ms; linger at 1000 ms.
 * Use known_receive_size only for a size
 * agreed out of band: an exact final block of SUB padding is then validated
 * and omitted. Legitimate trailing SUB/zero bytes within that size survive.
 * Non-NULL options apply only to XMODEM and must specify every field.
 * File preparation, protocol, publication and cleanup run on a worker.
 * Path/permission errors for XMODEM are therefore reported through status.
 * Success is visible only after publication. Cancellation/free never join.
 * Cancellation (including session timeout) wins only before the atomic worker
 * publication gate; after that gate the actual publication result wins.
 * Regular file IO/publication cannot be preempted, so the session timeout is
 * cooperative and requires the initiating context to dispatch its timer. */
TioTransfer *tio_transfer_start_with_options(const char *socket_path, const char *path,
    guint protocol, gboolean receive, guint timeout_seconds,
    const TioTransferXmodemOptions *options, GError **error);
/* Calls and status inspection belong to the initiating thread/context. */
void tio_transfer_cancel(TioTransfer *transfer);
void tio_transfer_free(TioTransfer *transfer);
gboolean tio_transfer_active(const TioTransfer *transfer);
const char *tio_transfer_status(const TioTransfer *transfer);
gboolean tio_transfer_success(const TioTransfer *transfer);
