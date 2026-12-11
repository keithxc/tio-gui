/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>

typedef struct { gint start, end; } TioSearchMatch;
typedef enum { TIO_SEARCH_NEXT, TIO_SEARCH_FIRST, TIO_SEARCH_REFRESH } TioSearchMode;
typedef enum {
    TIO_SEARCH_OK, TIO_SEARCH_EMPTY, TIO_SEARCH_PATTERN_LONG,
    TIO_SEARCH_TEXT_LARGE, TIO_SEARCH_INVALID, TIO_SEARCH_LIMIT
} TioSearchStatus;

/* Borrowed until the next search or buffer mutation; offsets are GTK characters.
 * UI thread only. Each buffer owns its compiled query and bounded result cache. */
const GArray *tio_console_search_matches(GtkTextBuffer *buffer, const char *query,
    gboolean match_case, gboolean regex, TioSearchStatus *status, const char **detail);
gboolean tio_console_search_present(GtkTextView *view, const char *query,
    gboolean match_case, gboolean regex, gboolean forward, TioSearchMode mode,
    GtkLabel *feedback, GtkWidget *entry, const char *(*translate)(const char *));
/* Resolve translations in the caller: native and desktop use different catalogs. */
static inline const char *tio_console_search_translate(const char *id)
{
#ifdef _
    return _(id);
#else
    return g_dgettext(NULL, id);
#endif
}
static inline gboolean tio_console_search(GtkTextView *view, const char *query,
    gboolean match_case, gboolean regex, gboolean forward, TioSearchMode mode,
    GtkLabel *feedback, GtkWidget *entry)
{
    return tio_console_search_present(view, query, match_case, regex, forward,
        mode, feedback, entry, tio_console_search_translate);
}
void tio_console_font(GtkWidget *widget, guint points);
