/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>
/* Serialized content is the selection token. Resolve afresh; never reuse an
 * index from another editor's snapshot. Identical duplicates are ambiguous. */
static inline guint tio_sequence_resolve(GPtrArray *saved, const char *token)
{
    guint found = G_MAXUINT;
    for (guint i = 0; token && i < saved->len; ++i) {
        if (g_strcmp0(token, g_ptr_array_index(saved, i))) continue;
        if (found != G_MAXUINT) return G_MAXUINT;
        found = i;
    }
    return found;
}
static inline GPtrArray *tio_sequence_snapshot(GPtrArray *saved)
{
    GPtrArray *copy = g_ptr_array_new_with_free_func(g_free);
    for (guint i = 0; i < saved->len; ++i)
        g_ptr_array_add(copy, g_strdup(g_ptr_array_index(saved, i)));
    return copy;
}
