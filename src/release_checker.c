#include "release_checker.h"
#include "release_http.h"

#include <stdlib.h>
#include <string.h>

#define AUTO_THROTTLE_SECONDS (6 * 60 * 60)
#define PERIODIC_SECONDS (12 * 60 * 60)

struct _TioReleaseChecker {
    GObject parent_instance;
    TioUpdateCache cache;
    TioCheckStatus status;
    GCancellable *pending;
    guint startup_timer, periodic_timer, generation;
    gboolean started, simulation, pending_manual;
    gboolean ready, auto_dirty, queued_check, queued_manual;
    gint ignored_request;
    gint64 last_attempt;
};

typedef struct {
    gchar *url, *etag;
    guint generation;
} Request;

typedef struct {
    TioReleaseResponse http;
    TioRelease release;
} CheckedResponse;

typedef struct {
    TioUpdateCache cache;
    guint generation;
} LoadRequest;

typedef struct {
    TioUpdateCache *cache;
    gboolean preferences_only, auto_changed;
    gint ignored_request;
} CacheWrite;

G_DEFINE_TYPE(TioReleaseChecker, tio_release_checker, G_TYPE_OBJECT)
static guint changed_signal;
static void load_worker(GTask *task, gpointer source, gpointer task_data, GCancellable *cancel);
static void load_finished(GObject *source, GAsyncResult *result, gpointer unused);
static void load_request_free(gpointer data);

static gboolean enabled_env(const gchar *key)
{
    const gchar *value = g_getenv(key);
    return value && (g_ascii_strcasecmp(value, "true") == 0 ||
        g_ascii_strcasecmp(value, "yes") == 0 || strcmp(value, "1") == 0);
}

static gboolean network_allowed(TioReleaseChecker *self, const gchar *url)
{
    if (self->simulation || enabled_env("TIO_GUI_DISABLE_UPDATE_CHECK") ||
        !tio_release_http_endpoint_allowed(url)) return FALSE;
    /* Test fixtures may opt into numeric loopback only. Explicit disable wins. */
    if (strcmp(url, TIO_RELEASE_API_URL) != 0) return TRUE;
    if (g_test_initialized() || enabled_env("TIO_GUI_HEADLESS") ||
        g_getenv("TIO_MATRIX_ISOLATED_CONFIG") || g_getenv("CTEST_FULL_OUTPUT") ||
        g_getenv("CTEST_INTERACTIVE_DEBUG_MODE") || g_getenv("DART_TEST_FROM_DART")) return FALSE;
    const gchar *program = g_get_prgname();
    if (program && (g_str_has_suffix(program, "-test") ||
        g_str_has_suffix(program, "-test.exe"))) return FALSE;
    const gchar *backend = g_getenv("GDK_BACKEND");
    if (backend && (strstr(backend, "offscreen") || strstr(backend, "headless") ||
        strstr(backend, "broadway") || strcmp(backend, "test") == 0)) return FALSE;
#if !defined(__APPLE__) && !defined(_WIN32)
    if (!g_getenv("DISPLAY") && !g_getenv("WAYLAND_DISPLAY")) return FALSE;
#endif
    return TRUE;
}

static const gchar *endpoint(void)
{
    const gchar *override = g_getenv("TIO_GUI_UPDATE_API_URL");
    return override && *override ? override : TIO_RELEASE_API_URL;
}

static void changed(TioReleaseChecker *self)
{
    g_signal_emit(self, changed_signal, 0);
}

static GThreadPool *cache_writer;

static void write_cache(gpointer data, gpointer unused)
{
    (void)unused;
    CacheWrite *write = data;
    TioUpdateCache *cache = write->cache;
    if (write->preferences_only) {
        /* Preserve cached metadata even if the process exits before the async
         * load callback can reconcile preferences on the application context. */
        TioUpdateCache loaded;
        tio_update_cache_init(&loaded);
        loaded.settings_path = g_strdup(cache->settings_path);
        tio_update_cache_load(&loaded);
        if (write->auto_changed) loaded.auto_check_updates = cache->auto_check_updates;
        if (write->ignored_request > 0) tio_update_ignore(&loaded);
        else if (write->ignored_request < 0) tio_update_restore(&loaded);
        tio_update_cache_clear(cache);
        *cache = loaded;
    }
    g_autoptr(GError) error = NULL;
    if (!tio_update_cache_save(cache, &error))
        g_debug("Could not save update preferences: %s", error->message);
    tio_update_cache_clear(cache);
    g_free(cache);
    g_free(write);
}

static void drain_cache_writer(void)
{
    /* Normal return from main/exit waits for preferences queued before shutdown. */
    g_thread_pool_free(cache_writer, FALSE, TRUE);
}

static TioUpdateCache *copy_cache(const TioUpdateCache *cache)
{
    TioUpdateCache *copy = g_new0(TioUpdateCache, 1);
    *copy = *cache;
    copy->etag = g_strdup(cache->etag);
    copy->ignored_tag = g_strdup(cache->ignored_tag);
    copy->settings_path = g_strdup(cache->settings_path);
    /* Resolve environment overrides now rather than on a later worker turn. */
    if (!copy->settings_path) copy->settings_path = g_strdup(g_getenv("TIO_GUI_SETTINGS_PATH"));
    const TioRelease *release = &cache->release;
    copy->release.tag = g_strdup(release->tag);
    copy->release.url = g_strdup(release->url);
    copy->release.published = g_strdup(release->published);
    copy->release.name = g_strdup(release->name);
    copy->release.body = g_strdup(release->body);
    copy->release.notice = g_strdup(release->notice);
    copy->release.summary = g_strdup(release->summary);
    copy->release.notices = NULL;
    if (release->notices) {
        copy->release.notices = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
        GHashTableIter iter;
        gpointer key, value;
        g_hash_table_iter_init(&iter, release->notices);
        while (g_hash_table_iter_next(&iter, &key, &value))
            g_hash_table_insert(copy->release.notices, g_strdup(key), g_strdup(value));
    }
    return copy;
}

static void save(TioReleaseChecker *self)
{
    if (self->simulation) return;
    static gsize initialized;
    if (g_once_init_enter(&initialized)) {
        cache_writer = g_thread_pool_new(write_cache, NULL, 1, TRUE, NULL);
        atexit(drain_cache_writer);
        g_once_init_leave(&initialized, 1);
    }
    /* One FIFO for every checker, preserving writes across window lifetimes. */
    CacheWrite *write = g_new0(CacheWrite, 1);
    write->cache = copy_cache(&self->cache);
    write->preferences_only = !self->ready;
    write->auto_changed = self->auto_dirty;
    write->ignored_request = self->ignored_request;
    g_thread_pool_push(cache_writer, write, NULL);
}

static void stop_timers(TioReleaseChecker *self)
{
    if (self->startup_timer) g_source_remove(self->startup_timer);
    if (self->periodic_timer) g_source_remove(self->periodic_timer);
    self->startup_timer = self->periodic_timer = 0;
}

static void tio_release_checker_dispose(GObject *object)
{
    TioReleaseChecker *self = TIO_RELEASE_CHECKER(object);
    stop_timers(self);
    if (self->pending) g_cancellable_cancel(self->pending);
    G_OBJECT_CLASS(tio_release_checker_parent_class)->dispose(object);
}

static void tio_release_checker_finalize(GObject *object)
{
    TioReleaseChecker *self = TIO_RELEASE_CHECKER(object);
    tio_update_cache_clear(&self->cache);
    g_clear_object(&self->pending);
    G_OBJECT_CLASS(tio_release_checker_parent_class)->finalize(object);
}

static void tio_release_checker_class_init(TioReleaseCheckerClass *klass)
{
    GObjectClass *object = G_OBJECT_CLASS(klass);
    object->dispose = tio_release_checker_dispose;
    object->finalize = tio_release_checker_finalize;
    changed_signal = g_signal_new("changed", G_TYPE_FROM_CLASS(klass),
        G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void tio_release_checker_init(TioReleaseChecker *self)
{
    tio_update_cache_init(&self->cache);
    /* The UI matrix must never inspect or change the real update cache. */
    self->ready = g_getenv("TIO_MATRIX_ISOLATED_CONFIG") != NULL;
}

TioReleaseChecker *tio_release_checker_new(void)
{
    TioReleaseChecker *self = g_object_new(TIO_TYPE_RELEASE_CHECKER, NULL);
    if (!self->ready) {
        LoadRequest *request = g_new0(LoadRequest, 1);
        tio_update_cache_init(&request->cache);
        request->generation = self->generation;
        const gchar *override = g_getenv("TIO_GUI_SETTINGS_PATH");
        request->cache.settings_path = override && *override ? g_strdup(override) :
            g_build_filename(g_get_user_config_dir(), "tio-gui", "serial.ini", NULL);
        self->cache.settings_path = g_strdup(request->cache.settings_path);
        GTask *task = g_task_new(self, NULL, load_finished, NULL);
        g_task_set_task_data(task, request, load_request_free);
        g_task_run_in_thread(task, load_worker);
        g_object_unref(task);
    }
    return self;
}

gboolean tio_release_checker_ready(TioReleaseChecker *self)
{
    g_return_val_if_fail(TIO_IS_RELEASE_CHECKER(self), FALSE);
    return self->ready;
}

static void load_request_free(gpointer data)
{
    LoadRequest *request = data;
    tio_update_cache_clear(&request->cache);
    g_free(request);
}

static void load_worker(GTask *task, gpointer source, gpointer task_data, GCancellable *cancel)
{
    (void)source; (void)cancel;
    LoadRequest *request = task_data;
    tio_update_cache_load(&request->cache);
    g_task_return_boolean(task, TRUE);
}

static void load_finished(GObject *source, GAsyncResult *result, gpointer unused)
{
    (void)unused;
    TioReleaseChecker *self = TIO_RELEASE_CHECKER(source);
    LoadRequest *request = g_task_get_task_data(G_TASK(result));
    if (!g_task_propagate_boolean(G_TASK(result), NULL) ||
        request->generation != self->generation) return;
    gboolean automatic = self->cache.auto_check_updates;
    tio_update_cache_clear(&self->cache);
    self->cache = request->cache;
    request->cache = (TioUpdateCache){0};
    self->ready = TRUE;
    if (self->auto_dirty) self->cache.auto_check_updates = automatic;
    if (self->ignored_request > 0) tio_update_ignore(&self->cache);
    else if (self->ignored_request < 0) tio_update_restore(&self->cache);
    self->status = self->cache.last_check_unix ? TIO_CHECK_OK : TIO_CHECK_IDLE;
    if (self->auto_dirty || self->ignored_request) save(self);
    gboolean check = self->queued_check, manual = self->queued_manual;
    self->queued_check = self->queued_manual = FALSE;
    changed(self);
    if (check) tio_release_checker_check(self, manual);
}

const TioUpdateCache *tio_release_checker_cache(TioReleaseChecker *self)
{
    g_return_val_if_fail(TIO_IS_RELEASE_CHECKER(self), NULL);
    return &self->cache;
}

TioCheckStatus tio_release_checker_status(TioReleaseChecker *self)
{
    g_return_val_if_fail(TIO_IS_RELEASE_CHECKER(self), TIO_CHECK_IDLE);
    return self->status;
}

static void request_free(gpointer data)
{
    Request *request = data;
    g_free(request->url);
    g_free(request->etag);
    g_free(request);
}

static void response_free(gpointer data)
{
    CheckedResponse *response = data;
    tio_release_response_clear(&response->http);
    tio_release_clear(&response->release);
    g_free(response);
}

static void request_worker(GTask *task, gpointer source, gpointer task_data,
                           GCancellable *cancellable)
{
    (void)source;
    Request *request = task_data;
    CheckedResponse *response = g_new0(CheckedResponse, 1);
    GError *error = NULL;
    gboolean ok = tio_release_http_get(request->url, request->etag, cancellable, &response->http, &error);
    if (ok && response->http.status == 200) {
        gsize length;
        const gchar *json = g_bytes_get_data(response->http.body, &length);
        ok = tio_release_parse(json, (gssize)length, &response->release, &error);
    }
    g_clear_pointer(&response->http.body, g_bytes_unref);
    if (!ok) {
        response_free(response);
        g_task_return_error(task, error);
    } else g_task_return_pointer(task, response, response_free);
}

static void request_finished(GObject *source, GAsyncResult *result, gpointer unused)
{
    (void)unused;
    TioReleaseChecker *self = TIO_RELEASE_CHECKER(source);
    Request *request = g_task_get_task_data(G_TASK(result));
    g_autoptr(GError) error = NULL;
    CheckedResponse *response = g_task_propagate_pointer(G_TASK(result), &error);
    if (request->generation != self->generation) { if (response) response_free(response); return; }
    g_clear_object(&self->pending);
    gboolean ok = FALSE;
    if (response && response->http.status == 304) {
        /* 304 is meaningful only for the cached metadata matching our ETag. */
        ok = self->cache.release.tag && request->etag;
    } else if (response && response->http.status == 200) {
        TioRelease release = response->release;
        response->release = (TioRelease){0};
        tio_release_clear(&self->cache.release);
        self->cache.release = release;
        g_free(self->cache.etag);
        self->cache.etag = g_strdup(response->http.etag);
        if (g_strcmp0(self->cache.ignored_tag, release.tag) != 0 ||
            release.level == TIO_RELEASE_CRITICAL ||
            !tio_release_newer(&release, TIO_GUI_VERSION)) tio_update_restore(&self->cache);
        ok = TRUE;
    }
    if (ok) {
        self->cache.last_check_unix = g_get_real_time() / G_USEC_PER_SEC;
        self->status = TIO_CHECK_OK;
        save(self);
    } else {
        /* Background failures leave the cached notice quiet and usable. */
        self->status = self->pending_manual ? TIO_CHECK_ERROR :
            (self->cache.release.tag ? TIO_CHECK_OK : TIO_CHECK_IDLE);
    }
    if (response) response_free(response);
    changed(self);
}

void tio_release_checker_check(TioReleaseChecker *self, gboolean manual)
{
    g_return_if_fail(TIO_IS_RELEASE_CHECKER(self));
    const gchar *url = endpoint();
    if (!network_allowed(self, url)) return;
    if (!self->ready) {
        self->queued_check = TRUE;
        if (manual) self->queued_manual = TRUE;
        self->status = TIO_CHECK_BUSY;
        changed(self);
        return;
    }
    if (self->pending) { if (manual) self->pending_manual = TRUE; return; }
    if (!manual) {
        if (!self->cache.auto_check_updates) return;
        gint64 now = g_get_real_time() / G_USEC_PER_SEC;
        gint64 elapsed = now - self->cache.last_check_unix;
        if (self->cache.last_check_unix > 0 && elapsed >= 0 && elapsed < AUTO_THROTTLE_SECONDS) return;
        if (self->last_attempt && g_get_monotonic_time() - self->last_attempt <
            (gint64)AUTO_THROTTLE_SECONDS * G_USEC_PER_SEC) return;
    }
    self->last_attempt = g_get_monotonic_time();
    self->pending_manual = manual;
    self->status = TIO_CHECK_BUSY;
    self->pending = g_cancellable_new();
    Request *request = g_new0(Request, 1);
    request->url = g_strdup(url);
    if (self->cache.release.tag && tio_release_http_etag_valid(self->cache.etag))
        request->etag = g_strdup(self->cache.etag);
    request->generation = self->generation;
    GTask *task = g_task_new(self, self->pending, request_finished, NULL);
    g_task_set_task_data(task, request, request_free);
    g_task_run_in_thread(task, request_worker);
    g_object_unref(task);
    changed(self);
}

static gboolean startup_check(gpointer data)
{
    TioReleaseChecker *self = data;
    self->startup_timer = 0;
    tio_release_checker_check(self, FALSE);
    return G_SOURCE_REMOVE;
}

static gboolean periodic_check(gpointer data)
{
    tio_release_checker_check(data, FALSE);
    return G_SOURCE_CONTINUE;
}

void tio_release_checker_start(TioReleaseChecker *self)
{
    g_return_if_fail(TIO_IS_RELEASE_CHECKER(self));
    if (self->started) return;
    self->started = TRUE;
    if (!network_allowed(self, endpoint())) return;
    self->startup_timer = g_timeout_add(3500, startup_check, self);
    self->periodic_timer = g_timeout_add_seconds(PERIODIC_SECONDS, periodic_check, self);
}

void tio_release_checker_set_auto(TioReleaseChecker *self, gboolean enabled)
{
    g_return_if_fail(TIO_IS_RELEASE_CHECKER(self));
    if (!self->ready) {
        self->auto_dirty = TRUE;
        self->cache.auto_check_updates = !!enabled;
        save(self);
        changed(self);
        return;
    }
    if (self->cache.auto_check_updates == !!enabled) return;
    self->cache.auto_check_updates = !!enabled;
    save(self);
    changed(self);
}

void tio_release_checker_set_ignored(TioReleaseChecker *self, gboolean ignored)
{
    g_return_if_fail(TIO_IS_RELEASE_CHECKER(self));
    if (!self->ready) {
        self->ignored_request = ignored ? 1 : -1;
        save(self);
        return;
    }
    if (ignored) {
        if (!tio_update_ignore(&self->cache)) return;
    } else tio_update_restore(&self->cache);
    save(self);
    changed(self);
}

void tio_release_checker_simulate(TioReleaseChecker *self, const gchar *json)
{
    g_return_if_fail(TIO_IS_RELEASE_CHECKER(self));
    self->simulation = TRUE;
    self->ready = TRUE;
    self->queued_check = self->queued_manual = FALSE;
    stop_timers(self);
    self->generation++;
    if (self->pending) g_cancellable_cancel(self->pending);
    g_clear_object(&self->pending);
    tio_update_cache_clear(&self->cache);
    tio_update_cache_init(&self->cache);
    self->status = json && tio_release_parse(json, -1, &self->cache.release, NULL) ?
        TIO_CHECK_OK : TIO_CHECK_IDLE;
    changed(self);
}
