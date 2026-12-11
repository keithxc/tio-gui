/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>

typedef struct {
    gchar *payload;
    guint mode, ending, crc, delay_ms;
    gchar *expect; /* Literal text escapes (including \\x00), or byte regex. */
    guint expect_mode, timeout_ms; /* 0=none, 1=literal, 2=regex; 1..60000 ms */
    gboolean timeout_continue;
} TioSequenceStep;

typedef struct {
    gchar *name;
    GPtrArray *steps;
    guint repeat_count; /* 1=one pass, 0=continuous; maximum 1000000 */
} TioSequence;

typedef struct _TioSequenceRunner TioSequenceRunner;
/* WAIT leaves the current step pending. ACCEPT means the transport owns a copy.
 * PROBE is read-only, receives NULL bytes, and MUST NOT enqueue a write.
 * The transport must report WAIT until its prior write ends. */
typedef enum { TIO_SEQUENCE_WAIT, TIO_SEQUENCE_ACCEPT, TIO_SEQUENCE_ERROR } TioSequenceSendResult;
typedef enum { TIO_SEQUENCE_PROBE, TIO_SEQUENCE_WRITE } TioSequenceOperation;
typedef TioSequenceSendResult (*TioSequenceSend)(TioSequenceOperation, const GByteArray *, gpointer);

TioSequence *tio_sequence_new(const char *name);
void tio_sequence_free(TioSequence *sequence);
void tio_sequence_add(TioSequence *sequence, const char *payload, guint mode,
                      guint ending, guint crc, guint delay_ms);
gboolean tio_sequence_validate(const TioSequence *sequence, GError **error);
gchar *tio_sequence_encode(const TioSequence *sequence, gsize *length);
TioSequence *tio_sequence_decode(const char *text, gsize length, GError **error);

TioSequenceRunner *tio_sequence_runner_new(const TioSequence *sequence, gboolean loop,
                                         TioSequenceSend send, gpointer data, GError **error);
/* loop=TRUE preserves the legacy continuous override; FALSE uses repeat_count.
 * Feed raw RX on the main context, even when display rendering is frozen.
 * Only bytes arriving after WRITE returns ACCEPT are eligible; no old tail is
 * reused by the next step. Literal matching is streaming; regex retains at most
 * 8192 bytes per wait and aborts on overflow or PCRE resource-limit errors. */
void tio_sequence_runner_feed(TioSequenceRunner *runner, const guint8 *bytes, gsize length);
void tio_sequence_runner_feed_at(TioSequenceRunner *runner, const guint8 *bytes,
                                 gsize length, gint64 arrival_us);
void tio_sequence_runner_free(TioSequenceRunner *runner);
void tio_sequence_runner_pause(TioSequenceRunner *runner, gboolean paused);
gboolean tio_sequence_runner_active(const TioSequenceRunner *runner);
gboolean tio_sequence_runner_failed(const TioSequenceRunner *runner);
guint tio_sequence_runner_step(const TioSequenceRunner *runner);
guint tio_sequence_runner_pass(const TioSequenceRunner *runner);

gboolean tio_sequence_runner_paused(const TioSequenceRunner *runner);
