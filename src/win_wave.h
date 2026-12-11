/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "windows_console_private.h"
void win_wave_attach(Tab *tab, GtkMenuButton *history);
void win_wave_stop(Tab *tab);
void win_wave_sequences(GtkButton *button, gpointer data);
gboolean win_wave_busy(Tab *tab);
void win_wave_received(Tab *tab, const guint8 *bytes, gsize length, gint64 arrival_us);
void win_wave_display_attach(Tab *tab);
void win_wave_display_detach(Tab *tab);
void win_wave_display_feed(Tab *tab, gboolean received, const guint8 *bytes, gsize length, gint64 arrival_us);
void win_wave_display_clear(Tab *tab);
void win_wave_display_tick(Tab *tab);
GtkWidget *win_wave_mouse_preference(App *app);
void win_wave_deck_attach(Tab *tab);
