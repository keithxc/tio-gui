/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "desktop_state.h"
void desktop_display_attach(TioTab *tab);
void desktop_display_cleanup(TioTab *tab);
void desktop_display_pause(TioTab *tab, gboolean pause);
gboolean desktop_display_paused(TioTab *tab);
/* NULL means the active live surface is VTE; otherwise use for menu copy/select. */
GtkTextView *desktop_display_active_view(TioTab *tab);
void desktop_display_feed(TioTab *tab, gboolean received, const guint8 *bytes, gsize length, gint64 arrival_us);
void desktop_display_tick(TioTab *tab);
