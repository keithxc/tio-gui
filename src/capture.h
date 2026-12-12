/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gio/gio.h>
typedef struct _TioCapture TioCapture;
typedef enum { TIO_CAPTURE_RX, TIO_CAPTURE_TX, TIO_CAPTURE_CONNECT,
               TIO_CAPTURE_DISCONNECT, TIO_CAPTURE_PARAMETERS, TIO_CAPTURE_INPUT,
               TIO_CAPTURE_LINES } TioCaptureKind;
/* Retention expires only parts created by this recording, after a replacement
 * header and complete event are written. Renamed/replaced files are preserved. */
TioCapture *tio_capture_new(const char *path, guint64 part_bytes, guint part_seconds,
                            guint keep_files, guint64 disk_limit, const char *metadata, GError **error);
TioCapture *tio_capture_ref(TioCapture *capture);
void tio_capture_unref(TioCapture *capture);
/* time_us is a monotonic timestamp in microseconds. The first admitted event
 * establishes zero; later timestamps are clamped to preserve event order. */
gboolean tio_capture_record(TioCapture *capture, TioCaptureKind kind, const guint8 *data,
                            gsize length, gint64 time_us);
/* Only observed/driver-confirmed states; unchanged snapshots are suppressed. */
void tio_capture_lines(TioCapture *capture, guint supported, guint high, guint acknowledged, gint64 time_us);
void tio_capture_stop(TioCapture *capture);
gboolean tio_capture_finished(const TioCapture *capture);
const char *tio_capture_error(const TioCapture *capture);
const char *tio_capture_path(const TioCapture *capture);
/* Report FALSE visibly when recording starts: this directory cannot protect
 * deletion staging, so recording/rotation works but old parts are kept. */
gboolean tio_capture_automatic_cleanup(const TioCapture *capture);

typedef struct _TioReplay TioReplay;
typedef void (*TioReplayEvent)(TioCaptureKind kind, const guint8 *data, gsize length, gint64 time_us, gpointer user_data);
/* Load without starting; safe to call from a worker thread. Resume starts playback.
 * Reads legacy v1 JSONL and CRC-checked v2 .tio-cap files. v2 validates the
 * selected part and its mandatory end record before delivering any event. */
TioReplay *tio_replay_load(const char *path, TioReplayEvent event, gpointer data, GError **error);
TioReplay *tio_replay_new(const char *path, TioReplayEvent event, gpointer data, GError **error);
void tio_replay_free(TioReplay *replay);
void tio_replay_pause(TioReplay *replay, gboolean paused);
void tio_replay_speed(TioReplay *replay, double speed);
/* Pauses and emits exactly one event without a transport or wall-clock wait. */
gboolean tio_replay_step(TioReplay *replay);
gboolean tio_replay_finished(const TioReplay *replay);
guint tio_replay_position(const TioReplay *replay);
guint tio_replay_count(const TioReplay *replay);
