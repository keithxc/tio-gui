/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include "settings.h"
/* Embed in the existing Capture/Log settings area. Edits update the supplied
 * live config; snapshot code must leave these three policy fields intact. */
GtkWidget *tio_log_rotation_controls(TioSessionConfig *config);
void tio_log_rotation_controls_sync(GtkWidget *controls);
void tio_log_rotation_controls_shutdown(GtkWidget *controls);
