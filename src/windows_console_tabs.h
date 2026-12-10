/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "windows_console_private.h"

void windows_console_tab_free(Tab *tab);
void windows_console_new_tab(App *app, const TioSessionConfig *config);
