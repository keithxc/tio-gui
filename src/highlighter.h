/* SPDX-License-Identifier: GPL-3.0-only */

#pragma once

#include <gtk/gtk.h>
#include "highlight_rules.h"

typedef struct _TioHighlighter TioHighlighter;

TioHighlighter *tio_highlighter_new(GtkTextBuffer *buffer);
void tio_highlighter_feed(TioHighlighter *highlighter, const guint8 *data,
                          gsize length);
void tio_highlighter_clear(TioHighlighter *highlighter);
void tio_highlighter_free(TioHighlighter *highlighter);
/* Current remote line position; FALSE when the remote hides its cursor. */
gboolean tio_highlighter_cursor(TioHighlighter *highlighter, GtkTextIter *iter);

/* Replace up to 32 bounded regex/color rules atomically; empty text resets. */
gboolean tio_highlighter_rules(TioHighlighter *highlighter, const char *ini, GError **error);

/* Render the latest partial line immediately (normally coalesced to 16 ms). */
void tio_highlighter_flush(TioHighlighter *highlighter);

/* Recolor existing plain text in bounded idle batches; never changes offsets. */
void tio_highlighter_reapply(TioHighlighter *highlighter);
/* A leaf mirror follows source rule changes; either side may be freed first. */
void tio_highlighter_mirror(TioHighlighter *source, TioHighlighter *mirror);

/* Native ANSI overlay has no builtins; paints the live tail and visible history. */
TioHighlighter *tio_highlighter_new_overlay(GtkTextView *view);
/* Borrowed, maintained even when the source is freed before its mirror. */
TioHighlighter *tio_highlighter_source(TioHighlighter *highlighter);
