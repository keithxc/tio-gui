/* SPDX-License-Identifier: GPL-3.0-only */
#define _DEFAULT_SOURCE
#include "native_serial_lines_private.h"
#ifndef G_OS_WIN32
#include <sys/ioctl.h>
#include <unistd.h>
#include <errno.h>
#endif

static void line_acknowledged(TioNativeSerial *s, guint line, gboolean high)
{
    const char *names[] = {"DTR", "RTS", "Break"};
    g_mutex_lock(&s->mutex);
    if (s->events && s->connected && !s->stop && s->event_count < 4094) {
        TioNativeEvent *event = g_new0(TioNativeEvent, 1);
        event->kind = TIO_NATIVE_STATUS; event->connected = TRUE;
        event->line_control = TRUE;
        event->arrival_us = g_get_monotonic_time();
        event->message = line == 2 ? g_strdup("Break completed (driver acknowledged)") :
            g_strdup_printf("%s %s (driver acknowledged; electrical level not measured)", names[line], high ? "High" : "Low");
        event->device = g_strdup(s->device); ++s->event_count;
        g_async_queue_push(s->events, event);
    }
    g_mutex_unlock(&s->mutex);
}
TioNativeLines tio_native_lines(TioNativeSerial *s)
{
    TioNativeLines result = {0};
    if (!s) return result;
    g_mutex_lock(&s->mutex);
    if (s->connected && !s->stop) { result = s->lines; result.connected = TRUE; }
    g_mutex_unlock(&s->mutex); return result;
}
/* Worker only. No second handle: opening a serial device can toggle DTR. */
void tio_native_lines_refresh(TioNativeSerial *s)
{
    TioNativeLines state = {0};
#ifdef G_OS_WIN32
    /* DCB exposes configured manual modes, not physical output levels.
     * EscapeCommFunction does not update DCB: retain only successful manual
     * commands from this session. status(FALSE) clears the snapshot. */
    g_mutex_lock(&s->mutex);
    TioNativeLines previous = s->connected ? s->lines : (TioNativeLines){0};
    g_mutex_unlock(&s->mutex);
    DCB dcb = {0}; dcb.DCBlength = sizeof dcb;
    if (GetCommState(s->port, &dcb)) {
        const guint modes[] = {dcb.fDtrControl, dcb.fRtsControl};
        for (guint i = 0; i < 2; ++i) {
            /* Both Windows manual modes are DISABLE=0 and ENABLE=1. */
            guint bit = 1u << i;
            if (modes[i] > 1) continue;
            state.supported |= bit;
            if ((previous.acknowledged & bit) ? (previous.high & bit) : modes[i] == 1)
                state.high |= bit;
            state.acknowledged |= bit;
        }
    } else {
        /* A transient status-read error cannot invent a new DCB state or
         * erase a successful manual command in the same owned session. */
        state.supported |= previous.acknowledged;
        state.acknowledged = previous.acknowledged;
        state.high |= previous.high & previous.acknowledged;
    }
    DWORD bits;
    if (GetCommModemStatus(s->port, &bits)) {
        state.supported |= TIO_LINE_CTS | TIO_LINE_DSR | TIO_LINE_DCD | TIO_LINE_RI;
        if (bits & MS_CTS_ON) state.high |= TIO_LINE_CTS;
        if (bits & MS_DSR_ON) state.high |= TIO_LINE_DSR;
        if (bits & MS_RLSD_ON) state.high |= TIO_LINE_DCD;
        if (bits & MS_RING_ON) state.high |= TIO_LINE_RI;
    }
#else
    int bits;
    if (ioctl(s->port, TIOCMGET, &bits) == 0) {
        const int masks[] = {TIOCM_DTR, TIOCM_RTS, TIOCM_CTS, TIOCM_DSR, TIOCM_CAR, TIOCM_RI};
        for (guint i = 0; i < G_N_ELEMENTS(masks); ++i) {
            state.supported |= 1u << i;
            if (bits & masks[i]) state.high |= 1u << i;
        }
    }
#endif
    if (s->config.flow == 1) state.supported &= ~TIO_LINE_RTS;
    state.high &= state.supported; state.acknowledged &= state.supported;
    g_mutex_lock(&s->mutex); s->lines = state; g_mutex_unlock(&s->mutex);
}
gboolean tio_native_lines_set(TioNativeSerial *s, guint line, gboolean high)
{
    if (line > 2 || (line == 1 && s->config.flow == 1)) {
#ifdef G_OS_WIN32
        SetLastError(ERROR_INVALID_PARAMETER);
#else
        errno = EINVAL;
#endif
        return FALSE;
    }
    if (line == 2) {
#ifdef G_OS_WIN32
        if (!SetCommBreak(s->port)) return FALSE;
#else
        if (ioctl(s->port, TIOCSBRK) < 0) return FALSE;
#endif
        for (guint i = 0; i < 25; i++) {
            g_mutex_lock(&s->mutex); gboolean stop = s->stop; g_mutex_unlock(&s->mutex);
            if (stop) break;
            g_usleep(10000);
        }
#ifdef G_OS_WIN32
        gboolean ok = ClearCommBreak(s->port);
#else
        gboolean ok = ioctl(s->port, TIOCCBRK) == 0;
#endif
        if (ok) line_acknowledged(s, line, high);
        return ok;
    }
#ifdef G_OS_WIN32
    DCB dcb = {0}; dcb.DCBlength = sizeof dcb;
    if (!GetCommState(s->port, &dcb)) return FALSE;
    if ((line == 0 ? dcb.fDtrControl : dcb.fRtsControl) > 1) {
        SetLastError(ERROR_INVALID_PARAMETER); return FALSE;
    }
    gboolean ok = EscapeCommFunction(s->port, line == 0 ? (high ? SETDTR : CLRDTR) : (high ? SETRTS : CLRRTS));
    if (ok) {
        guint bit = 1u << line;
        g_mutex_lock(&s->mutex);
        s->lines.supported |= bit; s->lines.acknowledged |= bit;
        if (high) s->lines.high |= bit; else s->lines.high &= ~bit;
        g_mutex_unlock(&s->mutex);
    }
#else
    int bit = line == 0 ? TIOCM_DTR : TIOCM_RTS;
    gboolean ok = ioctl(s->port, high ? TIOCMBIS : TIOCMBIC, &bit) == 0;
#endif
    if (ok) { tio_native_lines_refresh(s); line_acknowledged(s, line, high); }
    return ok;
}
gboolean tio_native_lines_pulse_start(TioNativeSerial *s, guint line, gboolean *restore)
{
    tio_native_lines_refresh(s);
    TioNativeLines before = tio_native_lines(s);
    if (line > 1 || !before.connected || !(before.supported & (1u << line))) {
#ifdef G_OS_WIN32
        SetLastError(ERROR_INVALID_PARAMETER);
#else
        errno = ENOTSUP;
#endif
        return FALSE;
    }
    *restore = !!(before.high & (1u << line));
    return tio_native_lines_set(s, line, !*restore);
}
