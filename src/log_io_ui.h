/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* Include after the frontend's translation macro. Counts are log bytes
 * (including configured formatting), which can differ from wire bytes. */
static inline gchar *tio_log_error_text(guint64 dropped, gboolean io_error)
{
    if (!dropped)
        return g_strdup(_("Could not finish writing the log"));
    g_autofree gchar *count = g_strdup_printf("%" G_GUINT64_FORMAT, dropped);
    gchar *message = g_strdup_printf(_("Log queue full. Dropped %s log bytes."), count);
    if (!io_error) return message;
    gchar *both = g_strconcat(message, " ", _("Could not finish writing the log"), NULL);
    g_free(message);
    return both;
}
