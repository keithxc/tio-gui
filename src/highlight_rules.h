/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#define TIO_HIGHLIGHT_RULE_LIMIT 32
#define TIO_HIGHLIGHT_PATTERN_LIMIT 1024
#define TIO_HIGHLIGHT_RULES_LIMIT 65536
/* Legacy regex is retained for old profiles; new UI defaults to literal. */
typedef struct {
    gchar *name, *pattern, *mode, *swatch, *color;
    gboolean insensitive, bold;
    GRegex *regex;
} TioHighlightRule;
GPtrArray *tio_highlight_rules_parse(const char *ini, GError **error);
gboolean tio_highlight_rules_validate(const char *ini, GError **error);
const char *tio_highlight_swatch_color(const char *swatch, gboolean dark);
const char *tio_highlight_rule_presets(void);
