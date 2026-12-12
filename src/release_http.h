#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

#define TIO_RELEASE_API_URL "https://api.github.com/repos/keithxc/tio-gui/releases/latest"
#define TIO_RELEASE_HTTP_LIMIT (1024u * 1024u)
#define TIO_RELEASE_HTTP_TIMEOUT_MS 12000
#ifndef TIO_GUI_VERSION
#define TIO_GUI_VERSION "0.0.0"
#endif
#define TIO_RELEASE_USER_AGENT "tio-gui/" TIO_GUI_VERSION " (Desktop)"

typedef struct {
    guint status;
    gchar *etag;
    GBytes *body;
} TioReleaseResponse;

/* Only the fixed production endpoint or numeric HTTP loopback is accepted. */
gboolean tio_release_http_endpoint_allowed(const gchar *url);
gboolean tio_release_http_etag_valid(const gchar *etag);
gboolean tio_release_http_get(const gchar *url, const gchar *etag,
                             GCancellable *cancellable, TioReleaseResponse *out,
                             GError **error);
void tio_release_response_clear(TioReleaseResponse *response);

/* Transport implementation helpers; the caller supplies the hard deadline. */
gboolean tio_release_http_append(GByteArray *body, const void *data, gsize size,
                                GError **error);
gboolean tio_release_http_backend(const gchar *url, const gchar *etag,
                                 GCancellable *cancellable,
                                 TioReleaseResponse *out, GError **error);

G_END_DECLS
