/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "capture.h"

/* Zero-initialize per serial session. The short retained reference prevents
 * capture-address reuse from suppressing a new recording's first snapshot. */
typedef struct {
    TioCapture *capture;
    guint baud;
    gboolean have_baud;
} TioDesktopCaptureBaud;

void tio_desktop_capture_baud_reset(TioDesktopCaptureBaud *state);
/* Call even when the refresh returns early, to release an ended recording.
 * The capture API exposes finished/error, but not stop-with-writes-pending;
 * a strict pre-ioctl stop gate additionally needs a capture-active query. */
gboolean tio_desktop_capture_baud_sync(TioDesktopCaptureBaud *state, TioCapture *capture);
/* Uses only the caller's already-borrowed serial fd; never owns or configures
 * it. TRUE means a changed, driver-reported output baud was recorded. */
gboolean tio_desktop_capture_baud_sample(TioDesktopCaptureBaud *state, TioCapture *capture, int fd);
