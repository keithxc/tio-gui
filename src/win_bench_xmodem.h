/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>
#include "xmodem.h"

typedef struct _WinXmodem WinXmodem;
/* Only the worker calls the portable engine or touches files. Main-context
 * bridge calls are bounded and never retain a tab or native serial pointer. */
WinXmodem *win_xmodem_new(const char *path, const TioXmodemOptions *options);
void win_xmodem_unref(WinXmodem *job);
void win_xmodem_rx(WinXmodem *job, GBytes *bytes, gint64 arrival_us);
void win_xmodem_confirm(WinXmodem *job, gsize length);
GBytes *win_xmodem_output(WinXmodem *job);
void win_xmodem_submitted(WinXmodem *job);
void win_xmodem_cancel(WinXmodem *job);
void win_xmodem_abort(WinXmodem *job);
gboolean win_xmodem_snapshot(WinXmodem *job, guint64 *bytes, guint64 *blocks,
                            gboolean *success, gchar **message);
