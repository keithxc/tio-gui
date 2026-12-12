/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include "highlighter.h"
typedef struct _TioNativeTerminal TioNativeTerminal;
typedef void (*TioTerminalOutput)(const char *, gsize, gpointer);
typedef gboolean (*TioTerminalPasteCheck)(guint64 generation, gpointer data);
TioNativeTerminal *tio_terminal_new(TioTerminalOutput output, gpointer data);
GtkTextView *tio_terminal_view(TioNativeTerminal *terminal);
void tio_terminal_feed(TioNativeTerminal *terminal, const guint8 *bytes, gsize length);
void tio_terminal_render(TioNativeTerminal *terminal, gboolean follow);
gboolean tio_terminal_key(TioNativeTerminal *terminal, guint key, GdkModifierType modifiers);
void tio_terminal_paste(TioNativeTerminal *terminal, const char *text);
/* The check runs again after an asynchronous multiline confirmation, immediately
 * before emitting any paste bytes. Its data is the terminal output callback data. */
void tio_terminal_paste_checked(TioNativeTerminal *terminal, const char *text,
                                guint64 generation, TioTerminalPasteCheck check);
void tio_terminal_clear(TioNativeTerminal *terminal);
void tio_terminal_free(TioNativeTerminal *terminal);

/* Share receive keyword rules with the native ANSI CRT without rewriting text. */
void tio_terminal_set_highlighter(TioNativeTerminal *terminal, TioHighlighter *source);
