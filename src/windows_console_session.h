/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "windows_console_private.h"

void windows_console_follow_bottom(Tab *tab);
gboolean windows_console_tick(gpointer data);
gboolean windows_console_stop_tab(Tab *tab);
void windows_console_connect_clicked(GtkButton *button_, gpointer data);
gboolean windows_console_send_bytes(Tab *tab, GBytes *bytes);
gboolean windows_console_send_text(Tab *tab, const char *value, gboolean hex, guint ending);
void windows_console_send_clicked(GtkWidget *widget, gpointer data);
void windows_console_quick_clicked(GtkButton *b, gpointer data);
void windows_console_line_clicked(GtkButton *b, gpointer data);
void windows_console_clear_clicked(GtkButton *b, gpointer data);
void windows_console_port_selected(GObject *object, GParamSpec *pspec, gpointer data);
void windows_console_refresh_clicked(GtkButton *b, gpointer data);
void windows_console_profile_save(GtkButton *b, gpointer data);
void windows_console_profile_load(GtkButton *b, gpointer data);
void windows_console_log_choose(GtkButton *b, gpointer data);
