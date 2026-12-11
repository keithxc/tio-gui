/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "native_console_private.h"
/* Call once after display views, workspace and connection fields exist. */
void native_instrument_setup(Tab *tab);
void native_instrument_refresh(Tab *tab);
/* Supplied by display agent. Getter returns active text/HEX/dual selection view. */
GtkTextView *native_display_active_view(Tab *tab);
void native_display_pause(Tab *tab, gboolean paused);
gboolean native_display_paused(Tab *tab);

void native_instrument_line_clicked(GtkButton *button, gpointer data);
void native_instrument_pulse_clicked(GtkButton *button, gpointer data);
void native_instrument_register_line(Tab *tab, GtkWidget *button, guint line);
