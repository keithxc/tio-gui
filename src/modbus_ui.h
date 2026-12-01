/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
/* Binds this modal Modbus RTU tool to an otherwise idle active serial session socket. */
GtkWidget *tio_modbus_window(GtkWindow *parent, const char *socket_path);
