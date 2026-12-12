/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>
/* Keep portable Linux parity values intact even on native backends that reject
 * mark/space at connect. Indices 0..2 retain their historical widget meaning. */
static inline guint tio_serial_parity_index(const char *value)
{
    const char *const names[] = {"none", "odd", "even", "mark", "space"};
    for (guint i = 0; i < G_N_ELEMENTS(names); ++i) if (!g_strcmp0(value, names[i])) return i;
    return 0;
}
static inline const char *tio_serial_parity_value(guint index)
{
    const char *const names[] = {"none", "odd", "even", "mark", "space"};
    return names[index < G_N_ELEMENTS(names) ? index : 0];
}
