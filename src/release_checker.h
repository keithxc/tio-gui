#pragma once

#include <gio/gio.h>
#include "release_update.h"

G_BEGIN_DECLS

typedef enum {
    TIO_CHECK_IDLE,
    TIO_CHECK_BUSY,
    TIO_CHECK_OK,
    TIO_CHECK_ERROR
} TioCheckStatus;

#define TIO_TYPE_RELEASE_CHECKER (tio_release_checker_get_type())
G_DECLARE_FINAL_TYPE(TioReleaseChecker, tio_release_checker, TIO, RELEASE_CHECKER, GObject)

TioReleaseChecker *tio_release_checker_new(void);
const TioUpdateCache *tio_release_checker_cache(TioReleaseChecker *self);
TioCheckStatus tio_release_checker_status(TioReleaseChecker *self);
/* Disk cache loads on a worker; "changed" also signals readiness. */
gboolean tio_release_checker_ready(TioReleaseChecker *self);
/* Start once, 3.5s after startup and every 12h thereafter. No UI thread I/O. */
void tio_release_checker_start(TioReleaseChecker *self);
void tio_release_checker_check(TioReleaseChecker *self, gboolean manual);
void tio_release_checker_set_auto(TioReleaseChecker *self, gboolean enabled);
void tio_release_checker_set_ignored(TioReleaseChecker *self, gboolean ignored);
/* Switch permanently to an in-memory fixture. No saves or network afterwards. */
void tio_release_checker_simulate(TioReleaseChecker *self, const gchar *json);

/* All state changes emit the argument-free "changed" signal on the main context. */
G_END_DECLS
