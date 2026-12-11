/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <glib.h>

/* Clock-driven state machine; no source, worker or borrowed transport lifetime.
 * Count means completely confirmed writes, never queue acceptance. */
typedef struct {
    gboolean running, pending, failed;
    guint interval_ms, limit, completed;
    guint64 token;
    gint64 due_us;
} TioPeriodic;
void tio_periodic_start(TioPeriodic *p, guint interval_ms, guint count, gint64 now);
gboolean tio_periodic_due(const TioPeriodic *p, gint64 now);
guint64 tio_periodic_submit(TioPeriodic *p);
void tio_periodic_complete(TioPeriodic *p, guint64 token, gboolean ok, gint64 now);
/* Stop scheduling; an in-flight write retains the interlock until completion. */
void tio_periodic_stop(TioPeriodic *p);
/* Session loss/destruction invalidates any late completion. */
void tio_periodic_abort(TioPeriodic *p);
gboolean tio_periodic_active(const TioPeriodic *p);
