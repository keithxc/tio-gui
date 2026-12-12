/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
typedef const char *(*TioHighlightTranslate)(const char *);
/* Compact rule rows shared by native, VTE desktop and Windows GTK backends. */
GtkWidget *tio_highlight_editor_new(const char *ini, TioHighlightTranslate translate);
/* Caller owns result. Validates all rows before returning serialized settings. */
gchar *tio_highlight_editor_text(GtkWidget *editor, GError **error);
