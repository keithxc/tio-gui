/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "windows_console_private.h"

extern gchar *windows_console_native_font_path;
void windows_console_bundled_runtime(void);
void windows_console_apply_ui_font(App *app);
void windows_console_snapshot(Tab *tab);
gboolean windows_console_save(App *app, GError **error);
void windows_console_native_language(const char *language);
void windows_console_native_theme(App *app);
#ifdef G_OS_WIN32
gboolean windows_console_poll_system_theme(gpointer data);
#endif
GtkWidget *windows_console_preferences(App *app);
void windows_console_install_css(void);
