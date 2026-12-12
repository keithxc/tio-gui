#include "release_http.h"

#ifdef __APPLE__
#include <curl/curl.h>
#include <string.h>

typedef struct {
    GByteArray *body;
    gchar *etag;
    GError *error;
    GCancellable *cancel;
} CurlResponse;

static size_t receive_body(char *data, size_t unit, size_t count, void *user)
{
    CurlResponse *response = user;
    if (unit && count > G_MAXSIZE / unit) return 0;
    gsize size = unit * count;
    if (!tio_release_http_append(response->body, data, size, &response->error)) return 0;
    return size;
}

static size_t receive_header(char *data, size_t unit, size_t count, void *user)
{
    CurlResponse *response = user;
    if (unit && count > G_MAXSIZE / unit) return 0;
    gsize size = unit * count;
    if (size > 4096 + 32) return 0;
    g_autofree gchar *line = g_strndup(data, size);
    if (g_ascii_strncasecmp(line, "ETag:", 5) == 0) {
        gchar *value = g_strstrip(line + 5);
        if (tio_release_http_etag_valid(value)) {
            g_free(response->etag);
            response->etag = g_strdup(value);
        }
    } else if (g_ascii_strncasecmp(line, "Content-Length:", 15) == 0) {
        guint64 length = g_ascii_strtoull(line + 15, NULL, 10);
        if (length > TIO_RELEASE_HTTP_LIMIT) {
            g_set_error_literal(&response->error, G_IO_ERROR,
                G_IO_ERROR_MESSAGE_TOO_LARGE, "Release response exceeds 1 MiB");
            return 0;
        }
    }
    return size;
}

static int transfer_progress(void *user, curl_off_t total, curl_off_t now,
                             curl_off_t upload_total, curl_off_t upload_now)
{
    (void)total; (void)now; (void)upload_total; (void)upload_now;
    return g_cancellable_is_cancelled(user) ? 1 : 0;
}

gboolean tio_release_http_backend(const gchar *url, const gchar *etag,
                                 GCancellable *cancel, TioReleaseResponse *out,
                                 GError **error)
{
    static gsize initialized;
    if (g_once_init_enter(&initialized)) {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        g_once_init_leave(&initialized, 1);
    }
    CURL *curl = curl_easy_init();
    if (!curl) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot initialize HTTP");
        return FALSE;
    }
    CurlResponse response = {.body = g_byte_array_new(), .cancel = cancel};
    struct curl_slist *headers = NULL;
    headers = curl_slist_append(headers, "Accept: application/vnd.github+json");
    headers = curl_slist_append(headers, "X-GitHub-Api-Version: 2022-11-28");
    if (etag) {
        g_autofree gchar *conditional = g_strconcat("If-None-Match: ", etag, NULL);
        headers = curl_slist_append(headers, conditional);
    }
    curl_easy_setopt(curl, CURLOPT_URL, url);
    if (g_strcmp0(url, TIO_RELEASE_API_URL) != 0)
        curl_easy_setopt(curl, CURLOPT_PROXY, "");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, TIO_RELEASE_USER_AGENT);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 0L);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)TIO_RELEASE_HTTP_TIMEOUT_MS);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, (long)TIO_RELEASE_HTTP_TIMEOUT_MS);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)TIO_RELEASE_HTTP_LIMIT);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive_body);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, receive_header);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, transfer_progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, cancel);
    CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    gboolean ok = code == CURLE_OK && !g_cancellable_is_cancelled(cancel);
    if (!ok) {
        if (response.error) g_propagate_error(error, g_steal_pointer(&response.error));
        else g_set_error(error, G_IO_ERROR,
            code == CURLE_OPERATION_TIMEDOUT ? G_IO_ERROR_TIMED_OUT :
            (code == CURLE_FILESIZE_EXCEEDED ? G_IO_ERROR_MESSAGE_TOO_LARGE : G_IO_ERROR_FAILED),
            "Release HTTP request failed: %s", curl_easy_strerror(code));
    } else {
        out->status = (guint)status;
        out->etag = g_steal_pointer(&response.etag);
        out->body = g_byte_array_free_to_bytes(g_steal_pointer(&response.body));
    }
    g_clear_pointer(&response.body, g_byte_array_unref);
    g_free(response.etag);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return ok;
}
#endif
