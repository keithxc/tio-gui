#include "release_http.h"

#if !defined(__APPLE__) && !defined(_WIN32)
#include <libsoup/soup.h>

gboolean tio_release_http_backend(const gchar *url, const gchar *etag,
                                 GCancellable *cancel, TioReleaseResponse *out,
                                 GError **error)
{
    g_autoptr(SoupSession) session = soup_session_new();
    g_object_set(session, "timeout", TIO_RELEASE_HTTP_TIMEOUT_MS / 1000,
                 "user-agent", TIO_RELEASE_USER_AGENT, NULL);
    if (g_strcmp0(url, TIO_RELEASE_API_URL) != 0) {
        g_autoptr(GProxyResolver) direct = g_simple_proxy_resolver_new(NULL, NULL);
        g_object_set(session, "proxy-resolver", direct, NULL);
    }
    g_autoptr(SoupMessage) message = soup_message_new("GET", url);
    soup_message_add_flags(message, SOUP_MESSAGE_NO_REDIRECT);
    SoupMessageHeaders *headers = soup_message_get_request_headers(message);
    soup_message_headers_replace(headers, "Accept", "application/vnd.github+json");
    soup_message_headers_replace(headers, "X-GitHub-Api-Version", "2022-11-28");
    if (etag) soup_message_headers_replace(headers, "If-None-Match", etag);
    g_autoptr(GInputStream) stream = soup_session_send(session, message, cancel, error);
    if (!stream) return FALSE;
    headers = soup_message_get_response_headers(message);
    if (soup_message_headers_get_content_length(headers) > TIO_RELEASE_HTTP_LIMIT) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE,
                            "Release response exceeds 1 MiB");
        return FALSE;
    }
    out->status = soup_message_get_status(message);
    if (out->status != 200 && out->status != 304) return TRUE;
    g_autoptr(GByteArray) body = g_byte_array_new();
    guint8 buffer[16384];
    for (;;) {
        gssize count = g_input_stream_read(stream, buffer, sizeof buffer, cancel, error);
        if (count < 0) return FALSE;
        if (count == 0) break;
        if (!tio_release_http_append(body, buffer, (gsize)count, error)) return FALSE;
    }
    const gchar *value = soup_message_headers_get_one(headers, "ETag");
    if (tio_release_http_etag_valid(value)) out->etag = g_strdup(value);
    out->body = g_byte_array_free_to_bytes(g_steal_pointer(&body));
    return TRUE;
}
#endif
