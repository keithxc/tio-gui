#include "release_http.h"

#include <string.h>

typedef struct {
    GMutex mutex;
    GCond cond;
    gboolean done;
    gboolean expired;
    GCancellable *cancel;
    gint64 deadline;
} Deadline;

static gpointer deadline_wait(gpointer data)
{
    Deadline *deadline = data;
    g_mutex_lock(&deadline->mutex);
    while (!deadline->done) {
        if (!g_cond_wait_until(&deadline->cond, &deadline->mutex, deadline->deadline)) {
            deadline->expired = TRUE;
            g_mutex_unlock(&deadline->mutex);
            g_cancellable_cancel(deadline->cancel);
            return NULL;
        }
    }
    g_mutex_unlock(&deadline->mutex);
    return NULL;
}

static void cancel_child(GCancellable *parent, gpointer child)
{
    (void)parent;
    g_cancellable_cancel(child);
}

gboolean tio_release_http_endpoint_allowed(const gchar *url)
{
    if (g_strcmp0(url, TIO_RELEASE_API_URL) == 0) return TRUE;
    if (!url) return FALSE;
    g_autoptr(GUri) uri = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
    if (!uri || g_strcmp0(g_uri_get_scheme(uri), "http") != 0 ||
        g_uri_get_userinfo(uri) || g_uri_get_fragment(uri)) return FALSE;
    const gchar *host = g_uri_get_host(uri);
    if (!host || strchr(host, '%')) return FALSE;
    g_autoptr(GInetAddress) address = g_inet_address_new_from_string(host);
    return address && g_inet_address_get_is_loopback(address) &&
           g_uri_get_port(uri) != 0;
}

gboolean tio_release_http_etag_valid(const gchar *etag)
{
    if (!etag || !*etag || strlen(etag) > 4096) return FALSE;
    for (const guchar *p = (const guchar *)etag; *p; p++)
        if (*p < 32 || *p == 127) return FALSE;
    return TRUE;
}

gboolean tio_release_http_append(GByteArray *body, const void *data, gsize size,
                                GError **error)
{
    if (size > TIO_RELEASE_HTTP_LIMIT - body->len) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE,
                            "Release response exceeds 1 MiB");
        return FALSE;
    }
    g_byte_array_append(body, data, (guint)size);
    return TRUE;
}

void tio_release_response_clear(TioReleaseResponse *response)
{
    if (!response) return;
    g_clear_pointer(&response->etag, g_free);
    g_clear_pointer(&response->body, g_bytes_unref);
    response->status = 0;
}

gboolean tio_release_http_get(const gchar *url, const gchar *etag,
                             GCancellable *cancellable, TioReleaseResponse *out,
                             GError **error)
{
    g_return_val_if_fail(out != NULL, FALSE);
    *out = (TioReleaseResponse){0};
    if (!tio_release_http_endpoint_allowed(url)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                            "Release endpoint is not permitted");
        return FALSE;
    }
    Deadline deadline = {0};
    g_mutex_init(&deadline.mutex);
    g_cond_init(&deadline.cond);
    deadline.cancel = g_cancellable_new();
    deadline.deadline = g_get_monotonic_time() + TIO_RELEASE_HTTP_TIMEOUT_MS * 1000;
    gulong cancel_id = cancellable ? g_cancellable_connect(cancellable,
        G_CALLBACK(cancel_child), deadline.cancel, NULL) : 0;
    GThread *watchdog = g_thread_new("release-deadline", deadline_wait, &deadline);
    gboolean ok = tio_release_http_backend(url,
        tio_release_http_etag_valid(etag) ? etag : NULL, deadline.cancel, out, error);
    g_mutex_lock(&deadline.mutex);
    deadline.done = TRUE;
    g_cond_signal(&deadline.cond);
    g_mutex_unlock(&deadline.mutex);
    g_thread_join(watchdog);
    if (cancellable && cancel_id) g_cancellable_disconnect(cancellable, cancel_id);
    if (deadline.expired) {
        if (error) g_clear_error(error);
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT,
                            "Release request exceeded 12 seconds");
        ok = FALSE;
    }
    if (ok && out->status != 200 && out->status != 304) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    "Release request returned HTTP %u", out->status);
        ok = FALSE;
    }
    if (!ok) tio_release_response_clear(out);
    g_object_unref(deadline.cancel);
    g_cond_clear(&deadline.cond);
    g_mutex_clear(&deadline.mutex);
    return ok;
}
