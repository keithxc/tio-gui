/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "desktop_state.h"
#include "crt_lines.h"
void desktop_instrument_setup(TioTab *tab);
void desktop_instrument_refresh(TioTab *tab);
/* Linux pidfd duplicate of the observed child tty; never open the serial path.
 * Legacy evidence arguments are ignored. Advanced clicks may use manual tio. */
void desktop_instrument_lines(TioTab *tab, guint supported, guint high);
void desktop_instrument_lines_tick(TioTab *tab);
gboolean desktop_instrument_lines_current(TioTab *tab);
TioCrtLinesState desktop_instrument_line_state(TioTab *tab);
/* Before connection generation/state changes, raw stop and tab close/free. */
void desktop_instrument_lines_cancel(TioTab *tab);
GtkTextView *desktop_display_active_view(TioTab *tab);
void desktop_display_pause(TioTab *tab, gboolean paused);
gboolean desktop_display_paused(TioTab *tab);

void desktop_instrument_line_command(GtkButton *button, gpointer data);
