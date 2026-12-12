/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>

/* Configure once at startup, before creating workers. NULL uses the configured
 * build/install locale directory. Catalog strings remain valid for process life. */
void ui_language_init(const char *locale_directory);
gboolean ui_language_select(const char *language);
/* Actual catalog language, including a resolved system preference. */
const char *ui_language_current(void);
const char *ui_translate(const char *id) G_GNUC_FORMAT(1);
const char *ui_ntranslate(const char *id, const char *plural, gulong count);

#undef _
#define _(id) ui_translate(id)
