#include "release_http.h"

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>

typedef struct {
    gint references;
    GMutex mutex;
    GCond cond;
    DWORD event, error, count;
    gboolean cancelled;
    guint8 buffer[16384];
} WinRequest;

static void request_unref(WinRequest *request)
{
    if (!g_atomic_int_dec_and_test(&request->references)) return;
    g_cond_clear(&request->cond);
    g_mutex_clear(&request->mutex);
    g_free(request);
}

static void request_cancelled(GCancellable *cancel, gpointer data)
{
    (void)cancel;
    WinRequest *request = data;
    /* Cancellation only wakes the owner. That worker closes the async handle
     * and keeps this context alive until HANDLE_CLOSING has been delivered. */
    g_mutex_lock(&request->mutex);
    request->cancelled = TRUE;
    g_cond_signal(&request->cond);
    g_mutex_unlock(&request->mutex);
}

static void CALLBACK request_event(HINTERNET handle, DWORD_PTR context,
                                   DWORD event, void *info, DWORD length)
{
    (void)handle;
    WinRequest *request = (WinRequest *)context;
    if (!request) return;
    g_mutex_lock(&request->mutex);
    switch (event) {
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        request->event = event;
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        request->event = event;
        request->count = length;
        break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        request->error = ((WINHTTP_ASYNC_RESULT *)info)->dwError;
        break;
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
        break;
    default:
        break;
    }
    g_cond_signal(&request->cond);
    g_mutex_unlock(&request->mutex);
    /* This final callback cannot overlap another callback for this request. */
    if (event == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) request_unref(request);
}

static gboolean wait_event(WinRequest *request, DWORD event)
{
    g_mutex_lock(&request->mutex);
    while (!request->cancelled && !request->error && request->event != event)
        g_cond_wait(&request->cond, &request->mutex);
    gboolean ok = !request->cancelled && !request->error;
    request->event = 0;
    g_mutex_unlock(&request->mutex);
    return ok;
}

static gchar *response_header(HINTERNET request, DWORD query)
{
    DWORD size = 0;
    WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX,
                        NULL, &size, WINHTTP_NO_HEADER_INDEX);
    if (!size || size > 16384) return NULL;
    g_autofree WCHAR *buffer = g_malloc0(size + sizeof(WCHAR));
    if (!WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX,
                            buffer, &size, WINHTTP_NO_HEADER_INDEX)) return NULL;
    return g_utf16_to_utf8((gunichar2 *)buffer, -1, NULL, NULL, NULL);
}

gboolean tio_release_http_backend(const gchar *url, const gchar *etag,
                                 GCancellable *cancel, TioReleaseResponse *out,
                                 GError **error)
{
    g_autoptr(GUri) uri = g_uri_parse(url, G_URI_FLAGS_ENCODED, NULL);
    gboolean secure = g_strcmp0(g_uri_get_scheme(uri), "https") == 0;
    gint port = g_uri_get_port(uri);
    g_autofree gchar *path = g_strconcat(*g_uri_get_path(uri) ? g_uri_get_path(uri) : "/",
        g_uri_get_query(uri) ? "?" : "", g_uri_get_query(uri) ? g_uri_get_query(uri) : "", NULL);
    g_autofree gunichar2 *host = g_utf8_to_utf16(g_uri_get_host(uri), -1, NULL, NULL, NULL);
    g_autofree gunichar2 *wide_path = g_utf8_to_utf16(path, -1, NULL, NULL, NULL);
    g_autofree gunichar2 *agent = g_utf8_to_utf16(TIO_RELEASE_USER_AGENT, -1, NULL, NULL, NULL);
    g_autofree gchar *headers = g_strconcat("Accept: application/vnd.github+json\r\n",
        "X-GitHub-Api-Version: 2022-11-28\r\n", etag ? "If-None-Match: " : "",
        etag ? etag : "", etag ? "\r\n" : "", NULL);
    g_autofree gunichar2 *wide_headers = g_utf8_to_utf16(headers, -1, NULL, NULL, NULL);
    g_autofree gchar *length = NULL;
    g_autoptr(GByteArray) body = NULL;
    HINTERNET session = WinHttpOpen((WCHAR *)agent,
        g_strcmp0(url, TIO_RELEASE_API_URL) == 0 ? WINHTTP_ACCESS_TYPE_DEFAULT_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    HINTERNET connection = NULL, handle = NULL;
    WinRequest *request = g_new0(WinRequest, 1);
    request->references = 1;
    g_mutex_init(&request->mutex);
    g_cond_init(&request->cond);
    gulong cancel_id = 0;
    gboolean ok = FALSE;
    DWORD_PTR context = (DWORD_PTR)request;
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!session) goto finish;
    WinHttpSetTimeouts(session, TIO_RELEASE_HTTP_TIMEOUT_MS,
        TIO_RELEASE_HTTP_TIMEOUT_MS, TIO_RELEASE_HTTP_TIMEOUT_MS, TIO_RELEASE_HTTP_TIMEOUT_MS);
    connection = WinHttpConnect(session, (WCHAR *)host,
        (INTERNET_PORT)(port < 0 ? (secure ? 443 : 80) : port), 0);
    if (!connection) goto finish;
    handle = WinHttpOpenRequest(connection, L"GET", (WCHAR *)wide_path, NULL,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!handle || !WinHttpSetOption(handle, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof context) ||
        !WinHttpSetOption(handle, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy)) goto finish;
    g_atomic_int_inc(&request->references); /* Owned by the handle until HANDLE_CLOSING. */
    if (WinHttpSetStatusCallback(handle, request_event, WINHTTP_CALLBACK_FLAG_ALL_NOTIFICATIONS, 0)
        == WINHTTP_INVALID_STATUS_CALLBACK) { request_unref(request); goto finish; }
    cancel_id = g_cancellable_connect(cancel, G_CALLBACK(request_cancelled), request, NULL);
    if (g_cancellable_is_cancelled(cancel) ||
        !WinHttpSendRequest(handle, (WCHAR *)wide_headers, (DWORD)-1L,
            WINHTTP_NO_REQUEST_DATA, 0, 0, context) ||
        !wait_event(request, WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE)) goto finish;
    if (g_cancellable_is_cancelled(cancel) || !WinHttpReceiveResponse(handle, NULL) ||
        !wait_event(request, WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE)) goto finish;
    DWORD status = 0, size = sizeof status;
    if (!WinHttpQueryHeaders(handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) goto finish;
    out->status = status;
    if (status != 200 && status != 304) { ok = TRUE; goto finish; }
    length = response_header(handle, WINHTTP_QUERY_CONTENT_LENGTH);
    if (length && g_ascii_strtoull(length, NULL, 10) > TIO_RELEASE_HTTP_LIMIT) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE,
                            "Release response exceeds 1 MiB");
        goto finish;
    }
    body = g_byte_array_new();
    for (;;) {
        /* lpNumberOfBytesRead must be NULL for an asynchronous request. */
        if (g_cancellable_is_cancelled(cancel) ||
            !WinHttpReadData(handle, request->buffer, sizeof request->buffer, NULL) ||
            !wait_event(request, WINHTTP_CALLBACK_STATUS_READ_COMPLETE)) goto finish;
        if (!request->count) break;
        if (!tio_release_http_append(body, request->buffer, request->count, error)) goto finish;
    }
    out->etag = response_header(handle, WINHTTP_QUERY_ETAG);
    if (!tio_release_http_etag_valid(out->etag)) g_clear_pointer(&out->etag, g_free);
    out->body = g_byte_array_free_to_bytes(g_steal_pointer(&body));
    ok = TRUE;
finish:
    if (!ok && (!error || !*error))
        g_set_error_literal(error, G_IO_ERROR,
            g_cancellable_is_cancelled(cancel) ? G_IO_ERROR_CANCELLED : G_IO_ERROR_FAILED,
            "Release WinHTTP request failed");
    if (cancel_id) g_cancellable_disconnect(cancel, cancel_id);
    if (handle) WinHttpCloseHandle(handle);
    if (connection) WinHttpCloseHandle(connection);
    if (session) WinHttpCloseHandle(session);
    /* The handle reference keeps context/read buffer alive during async teardown,
     * even if CloseHandle fails or HANDLE_CLOSING is delivered after this return. */
    request_unref(request);
    return ok;
}
#endif
