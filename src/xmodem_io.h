/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gio/gio.h>
#include "xmodem.h"
/* Worker-thread-only bridge adapter. socket must be nonblocking; file is a
 * regular send file or private receive file. Does not take descriptor ownership.
 * Socket waits/output writes are bounded. Caller must cancel on its overall
 * session deadline. Regular file IO is cooperative, not preemptible; cancellation
 * never requires a thread join on the initiating context. */
gboolean tio_xmodem_run(GSocket *socket, int file, const TioXmodemOptions *options,
                         GCancellable *cancel, GError **error);
