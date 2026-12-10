/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "windows_console_private.h"

void windows_console_apply_font(Tab *tab);
void windows_console_serial_search_buffer_changed(GtkTextBuffer *buffer, gpointer data);
void windows_console_search_next(GtkWidget *widget, gpointer data);
void windows_console_search_previous(GtkWidget *widget, gpointer data);
void windows_console_search_changed(GtkWidget *widget, gpointer data);
gboolean windows_console_search_key(GtkEventControllerKey *controller, guint key, guint code,
                           GdkModifierType state, gpointer data);
gboolean windows_console_key_pressed(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state, gpointer data);
void windows_console_input_focus_enter(GtkEventControllerFocus *controller, gpointer data);
void windows_console_input_focus_leave(GtkEventControllerFocus *controller, gpointer data);
void windows_console_committed(GtkIMContext *context, const char *value, gpointer data);
gboolean windows_console_scroll_console(GtkEventControllerScroll *controller, double dx, double dy, gpointer data);
gboolean windows_console_workspace_key(GtkEventControllerKey *controller, guint key, guint code, GdkModifierType state, gpointer data);
void windows_console_search_mode_changed(GObject *object, GParamSpec *pspec, gpointer data);
