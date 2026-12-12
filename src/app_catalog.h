/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
/* Core-only tests preserve English diagnostics without UI catalog linkage.
 * Application targets select the same catalog as their visible controls. */
#ifdef TIO_APP_CATALOG
#ifdef TIO_NATIVE_I18N
#include "native_i18n.h"
#define TIO_CATALOG(id) native_translate(id)
#else
#include "ui_language.h"
#define TIO_CATALOG(id) ui_translate(id)
#endif
#else
#define TIO_CATALOG(id) (id)
#endif
