/* SPDX-License-Identifier: GPL-3.0-only */
#include "periodic.h"
void tio_periodic_start(TioPeriodic *p, guint interval_ms, guint count, gint64 now)
{
    g_return_if_fail(!tio_periodic_active(p));
    p->running = TRUE; p->failed = FALSE; p->completed = 0;
    p->interval_ms = CLAMP(interval_ms, 100u, 3600000u); p->limit = count; p->due_us = now;
}
gboolean tio_periodic_due(const TioPeriodic *p, gint64 now)
{ return p->running && !p->pending && now >= p->due_us; }
guint64 tio_periodic_submit(TioPeriodic *p)
{
    g_return_val_if_fail(!p->pending, 0);
    p->pending = TRUE;
    if (!++p->token) ++p->token;
    return p->token;
}
void tio_periodic_complete(TioPeriodic *p, guint64 token, gboolean ok, gint64 now)
{
    if (!p->pending || token != p->token) return;
    p->pending = FALSE;
    if (!ok) { p->failed = TRUE; p->running = FALSE; return; }
    if (p->completed < G_MAXUINT) ++p->completed;
    if (p->limit && p->completed >= p->limit) p->running = FALSE;
    p->due_us = now + (gint64)p->interval_ms * 1000;
}
void tio_periodic_stop(TioPeriodic *p) { p->running = FALSE; }
void tio_periodic_abort(TioPeriodic *p)
{ p->running = p->pending = FALSE; ++p->token; }
gboolean tio_periodic_active(const TioPeriodic *p) { return p->running || p->pending; }
