/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "native_console_private.h"
/* Attach after widgets/hex_rx exist. Detach before Tab and terminal disposal. */
void native_display_attach(Tab *tab);
void native_display_cleanup(Tab *tab);
void native_display_pause(Tab *tab, gboolean pause);
gboolean native_display_paused(Tab *tab);
GtkTextView *native_display_active_view(Tab *tab);
void native_display_feed(Tab *tab, gboolean received, const guint8 *bytes, gsize length, gint64 arrival_us);
void native_display_tick(Tab *tab);
