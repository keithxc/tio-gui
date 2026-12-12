/* SPDX-License-Identifier: GPL-3.0-only */
#include "desktop_capture_baud.h"
#include <string.h>
#ifdef __linux__
/* Keep the kernel termios ABI out of the VTE/libc termios translation unit. */
#include <asm/termbits.h>
#include <asm/ioctls.h>
#include <sys/ioctl.h>
#endif

void tio_desktop_capture_baud_reset(TioDesktopCaptureBaud *state)
{
    g_clear_pointer(&state->capture, tio_capture_unref);
    state->have_baud = FALSE;
    state->baud = 0;
}

gboolean tio_desktop_capture_baud_sync(TioDesktopCaptureBaud *state, TioCapture *capture)
{
    if (!capture || tio_capture_finished(capture) || tio_capture_error(capture)) {
        tio_desktop_capture_baud_reset(state);
        return FALSE;
    }
    if (state->capture != capture) {
        tio_desktop_capture_baud_reset(state);
        state->capture = tio_capture_ref(capture);
    }
    return TRUE;
}

gboolean tio_desktop_capture_baud_sample(TioDesktopCaptureBaud *state, TioCapture *capture, int fd)
{
    if (!tio_desktop_capture_baud_sync(state, capture)) return FALSE;
#if defined(__linux__) && defined(TCGETS2)
    struct termios2 actual = {0};
    if (ioctl(fd, TCGETS2, &actual) < 0) return FALSE;
    /* c_ospeed is a numeric rate, including BOTHER custom rates and valid B0.
     * Never substitute configured values or libc's encoded speed_t constants. */
    guint baud = actual.c_ospeed;
    if (state->have_baud && state->baud == baud) return FALSE;
    g_autofree gchar *message = g_strdup_printf("baud=%u (driver reported)", baud);
    if (!tio_capture_record(capture, TIO_CAPTURE_PARAMETERS, (const guint8 *)message,
                            strlen(message), g_get_monotonic_time())) {
        tio_desktop_capture_baud_reset(state);
        return FALSE;
    }
    state->baud = baud;
    state->have_baud = TRUE;
    return TRUE;
#else
    (void)fd;
    return FALSE;
#endif
}
