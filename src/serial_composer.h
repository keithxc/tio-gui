/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <gtk/gtk.h>
#include "periodic.h"

typedef enum {
    TIO_COMPOSER_READY, TIO_COMPOSER_BUSY, TIO_COMPOSER_DISCONNECTED,
    TIO_COMPOSER_FAILED
} TioComposerReady;
/* All callbacks execute on the GTK main thread. A successful send accepts a
 * copy; exactly one completion must follow, including partial-write failures.
 * Translate must use the application's existing catalog, not process gettext. */
typedef struct {
    TioComposerReady (*probe)(gpointer user);
    gboolean (*send)(GBytes *bytes, guint64 token, gpointer user, GError **error);
    void (*history)(const char *text, gpointer user);
    GPtrArray *(*history_items)(gpointer user); /* borrowed, oldest first */
    const char *(*translate)(const char *id);
    gpointer user;
    gboolean clear_on_send;
    guint initial_mode; /* 0 escaped text, 1 HEX, 2 literal UTF-8 bytes */
    void (*status)(const char *message, gpointer user); /* optional diagnostics */
    /* Optional preset storage, owned by the backend until shutdown. Appended
     * for standalone callers: NULL preserves the historical 1000/0 defaults.
     * Only interval/count are stored; drafts and live run tokens stay private. */
    guint *timed_interval_ms, *timed_count;
} TioComposerBackend;

/* Owns entry::activate and send::clicked; callers must not also connect them.
 * Adds Timed / HEX popovers to the registered send bar (or an ad hoc entry
 * row). No idle timer or additional visible workspace rows. */
void tio_composer_attach(GtkWidget *page, GtkWidget *parent, GtkEntry *entry,
                         GtkDropDown *ending, GtkButton *send,
                         const TioComposerBackend *backend);
void tio_composer_load(GtkWidget *page, const char *payload, guint mode,
                       guint ending, guint crc);
gboolean tio_composer_active(GtkWidget *page);
void tio_composer_stop(GtkWidget *page);
void tio_composer_disconnected(GtkWidget *page);
void tio_composer_send(GtkWidget *page);
void tio_composer_complete(GtkWidget *page, guint64 token, gboolean ok);
/* Native worker reports confirmed TX fragments. Exclusivity AND an empty
 * event queue before accepting a new send are mandatory (idle alone is not
 * sufficient). Token-based backends should use complete instead. */
void tio_composer_tx(GtkWidget *page, gsize length);
/* Call after backend connection/busy state changes (native tick may call it
 * cheaply). Also call after replacing a tab's config, including profile load.
 * Bound timed presets sync without starting/stopping a run or changing its
 * snapshot. Cached payload/preview and unchanged GTK properties stay intact. */
void tio_composer_refresh(GtkWidget *page);

/* Must run before freeing the backend/tab, even if page has external refs. */
void tio_composer_shutdown(GtkWidget *page);

void tio_composer_history_load(GtkWidget *page, const char *text);
/* Keep hidden legacy HEX test/control toggles synchronized with the selector. */
void tio_composer_bind_hex(GtkWidget *page, GtkCheckButton *hex);
