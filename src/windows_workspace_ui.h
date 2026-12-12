/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "windows_console_private.h"

/* Optional features live inside the existing settings/profile drawers. */
void windows_workspace_preferences(App *app, GtkWidget *box);
void windows_workspace_profiles(Tab *tab, GtkWidget *box);
void windows_workspace_rotation(Tab *tab, GtkWidget *box);
void windows_workspace_shutdown(Tab *tab);
void windows_workspace_refresh(App *app);
