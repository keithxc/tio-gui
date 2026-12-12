/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include "log_model.h"
GtkWidget *tio_analyzer_new(GtkWindow *parent, TioLogModel *model);

GtkWidget *tio_analyzer_open_replay(GtkWindow *parent);
/* Local path loads asynchronously through the chooser's production flow.
 * NULL opens the chooser. Playback owns a separate model and no transport. */
GtkWidget *tio_analyzer_open_replay_file(GtkWindow *parent, const char *path);

/* UI thread only; owner retains latest 128 chunks, at most 4096 bytes each.
 * time_us is the supplied transport timestamp (monotonic microseconds live). */
void tio_analyzer_record_frame(GtkWidget *owner, gboolean received, const guint8 *bytes, gsize length, gint64 time_us);
void tio_analyzer_set_frame_source(GtkWidget *window, GtkWidget *owner);
