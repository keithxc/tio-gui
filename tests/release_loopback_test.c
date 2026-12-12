#include "release_checker.h"
#include "release_http.h"

#include <glib/gstdio.h>
#include <string.h>

static const gchar fixture_json[] =
    "{\"tag_name\":\"v99.0.0\",\"draft\":false,\"prerelease\":false,"
    "\"html_url\":\"https://github.com/keithxc/tio-gui/releases/tag/v99.0.0\","
    "\"published_at\":\"2026-12-12T00:00:00Z\",\"name\":\"Fixture\",\"body\":\"Test\"}";

static void spin_for(guint milliseconds)
{
    gint64 until = g_get_monotonic_time() + milliseconds * 1000;
    while (g_get_monotonic_time() < until) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
}

static gboolean tick(gpointer data)
{
    (*(guint *)data)++;
    return G_SOURCE_CONTINUE;
}

static TioReleaseChecker *loaded_checker(void)
{
    TioReleaseChecker *checker = tio_release_checker_new();
    gint64 deadline = g_get_monotonic_time() + 3000000;
    while (!tio_release_checker_ready(checker) && g_get_monotonic_time() < deadline)
        spin_for(5);
    g_assert_true(tio_release_checker_ready(checker));
    return checker;
}

static void wait_for_check(TioReleaseChecker *checker)
{
    gint64 deadline = g_get_monotonic_time() + 15000000;
    guint ticks = 0;
    guint timer = g_timeout_add(10, tick, &ticks);
    while (tio_release_checker_status(checker) == TIO_CHECK_BUSY &&
           g_get_monotonic_time() < deadline) spin_for(5);
    g_source_remove(timer);
    g_assert_cmpint(tio_release_checker_status(checker), !=, TIO_CHECK_BUSY);
    /* The fixture intentionally delays every metadata response by 200ms. */
    if (g_strcmp0(g_getenv("TIO_LOOPBACK_CASE"), "offline") != 0)
        g_assert_cmpuint(ticks, >=, 10);
}

static void seed_cache(gint64 age)
{
    TioUpdateCache cache;
    tio_update_cache_init(&cache);
    g_assert_true(tio_release_parse(fixture_json, -1, &cache.release, NULL));
    cache.etag = g_strdup("\"fixture\"");
    cache.last_check_unix = g_get_real_time() / G_USEC_PER_SEC - age;
    g_assert_true(tio_update_ignore(&cache));
    g_assert_true(tio_update_cache_save(&cache, NULL));
    tio_update_cache_clear(&cache);
}

static void assert_cached(TioReleaseChecker *checker)
{
    const TioUpdateCache *cache = tio_release_checker_cache(checker);
    g_assert_cmpstr(cache->release.tag, ==, "v99.0.0");
    g_assert_cmpstr(cache->etag, ==, "\"fixture\"");
    g_assert_cmpstr(cache->ignored_tag, ==, "v99.0.0");
}

static void success_case(void)
{
    g_autoptr(TioReleaseChecker) checker = loaded_checker();
    tio_release_checker_check(checker, FALSE);
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_BUSY);
    wait_for_check(checker);
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_OK);
    const TioUpdateCache *cache = tio_release_checker_cache(checker);
    g_assert_cmpstr(cache->release.tag, ==, "v99.0.0");
    g_assert_cmpstr(cache->etag, ==, "\"fixture\"");
    g_assert_cmpint(cache->last_check_unix, >, 0);
    tio_release_checker_check(checker, FALSE); /* 6-hour throttle */
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_OK);
    tio_release_checker_set_auto(checker, FALSE);
    tio_release_checker_check(checker, FALSE);
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_OK);
    tio_release_checker_check(checker, TRUE); /* Manual bypass: receives 304 */
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_BUSY);
    wait_for_check(checker);
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_OK);
    tio_release_checker_set_auto(checker, TRUE);
    tio_release_checker_set_auto(checker, FALSE);
    tio_release_checker_set_ignored(checker, TRUE);
    tio_release_checker_set_ignored(checker, FALSE);
    tio_release_checker_set_ignored(checker, TRUE);
    assert_cached(checker);
}

static void failed_case(gboolean manual)
{
    seed_cache(7 * 3600);
    g_autoptr(TioReleaseChecker) checker = loaded_checker();
    gint64 checked = tio_release_checker_cache(checker)->last_check_unix;
    tio_release_checker_check(checker, manual);
    wait_for_check(checker);
    g_assert_cmpint(tio_release_checker_status(checker), ==,
                    manual ? TIO_CHECK_ERROR : TIO_CHECK_OK);
    assert_cached(checker);
    g_assert_cmpint(tio_release_checker_cache(checker)->last_check_unix, ==, checked);
    tio_release_checker_check(checker, FALSE); /* Failed attempts also throttle auto. */
    g_assert_cmpint(tio_release_checker_status(checker), !=, TIO_CHECK_BUSY);
}

static void transport_case(gint expected_error)
{
    TioReleaseResponse response = {0};
    g_autoptr(GError) error = NULL;
    gint64 start = g_get_monotonic_time();
    g_assert_false(tio_release_http_get(g_getenv("TIO_GUI_UPDATE_API_URL"),
                                       NULL, NULL, &response, &error));
    g_assert_nonnull(error);
    if (expected_error >= 0) g_assert_error(error, G_IO_ERROR, expected_error);
    g_assert_null(response.body);
    g_assert_null(response.etag);
    g_assert_cmpuint(response.status, ==, 0);
    gint64 elapsed = g_get_monotonic_time() - start;
    if (expected_error == G_IO_ERROR_TIMED_OUT) {
        g_assert_cmpint(elapsed, >=, 11500000);
        g_assert_cmpint(elapsed, <, 14000000);
    } else g_assert_cmpint(elapsed, <, 3000000);
}

static void guards_case(void)
{
    const gchar *invalid[] = {
        "https://example.com/releases/latest", "http://localhost:1234/",
        "http://192.168.1.1/", "http://127.0.0.1.evil.example/",
        "http://user@127.0.0.1/", "http://127.0.0.1/#fragment",
        "file:///tmp/latest", "https://127.0.0.1/", NULL
    };
    for (guint i = 0; invalid[i]; i++) {
        g_assert_false(tio_release_http_endpoint_allowed(invalid[i]));
        TioReleaseResponse response = {0};
        g_autoptr(GError) error = NULL;
        g_assert_false(tio_release_http_get(invalid[i], NULL, NULL, &response, &error));
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
    }
    g_assert_true(tio_release_http_endpoint_allowed(TIO_RELEASE_API_URL));
    g_assert_true(tio_release_http_endpoint_allowed("http://[::1]:1234/latest"));
    g_assert_true(tio_release_http_endpoint_allowed("http://127.0.0.1:1234/latest"));
    g_assert_false(tio_release_http_etag_valid("\"etag\"\r\nBad: value"));
    g_setenv("TIO_GUI_DISABLE_UPDATE_CHECK", "1", TRUE);
    g_autoptr(TioReleaseChecker) checker = loaded_checker();
    tio_release_checker_check(checker, FALSE);
    tio_release_checker_check(checker, TRUE);
    tio_release_checker_start(checker);
    spin_for(100);
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_IDLE);
    g_unsetenv("TIO_GUI_DISABLE_UPDATE_CHECK");
    g_unsetenv("TIO_GUI_UPDATE_API_URL");
    tio_release_checker_check(checker, TRUE); /* g_test guard forbids production. */
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_IDLE);
}

static void simulation_case(void)
{
    g_autoptr(TioReleaseChecker) checker = tio_release_checker_new();
    tio_release_checker_simulate(checker, fixture_json);
    tio_release_checker_set_auto(checker, FALSE);
    tio_release_checker_set_ignored(checker, TRUE);
    tio_release_checker_check(checker, TRUE);
    tio_release_checker_start(checker);
    spin_for(100);
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_OK);
    g_assert_cmpstr(tio_release_checker_cache(checker)->release.tag, ==, "v99.0.0");
    g_autofree gchar *path = tio_update_cache_path(tio_release_checker_cache(checker));
    g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
}

static void startup_case(void)
{
    g_autoptr(TioReleaseChecker) checker = tio_release_checker_new();
    tio_release_checker_start(checker);
    spin_for(2000);
    tio_release_checker_start(checker); /* Must not restart or duplicate timer. */
    spin_for(1100);
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_IDLE);
    spin_for(1000);
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_OK);
    tio_release_checker_start(checker);
    spin_for(200);
}

static void queued_case(gboolean request)
{
    seed_cache(0);
    g_autoptr(TioReleaseChecker) checker = tio_release_checker_new();
    g_assert_false(tio_release_checker_ready(checker));
    tio_release_checker_set_auto(checker, FALSE);
    tio_release_checker_set_ignored(checker, FALSE);
    if (request) {
        tio_release_checker_check(checker, TRUE);
        g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_BUSY);
        wait_for_check(checker);
    } else {
        gint64 deadline = g_get_monotonic_time() + 3000000;
        while (!tio_release_checker_ready(checker) && g_get_monotonic_time() < deadline)
            spin_for(5);
    }
    g_assert_true(tio_release_checker_ready(checker));
    g_assert_cmpint(tio_release_checker_status(checker), ==, TIO_CHECK_OK);
    const TioUpdateCache *cache = tio_release_checker_cache(checker);
    g_assert_false(cache->auto_check_updates);
    g_assert_null(cache->ignored_tag);
    g_assert_cmpstr(cache->release.tag, ==, "v99.0.0");
    g_assert_cmpstr(cache->etag, ==, "\"fixture\"");
}

static void cold_exit_case(void)
{
    seed_cache(0);
    g_autoptr(TioReleaseChecker) checker = tio_release_checker_new();
    g_assert_false(tio_release_checker_ready(checker));
    tio_release_checker_set_auto(checker, FALSE);
    tio_release_checker_set_ignored(checker, FALSE);
    /* No main-context iteration: atexit still drains explicit preference edits. */
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    const gchar *mode = g_getenv("TIO_LOOPBACK_CASE");
    g_assert_nonnull(mode);
    if (strcmp(mode, "success") == 0) success_case();
    else if (strcmp(mode, "500") == 0 || strcmp(mode, "offline") == 0) failed_case(TRUE);
    else if (strcmp(mode, "background500") == 0) failed_case(FALSE);
    else if (strcmp(mode, "checkoversize") == 0 || strcmp(mode, "checkchunked") == 0 ||
             strcmp(mode, "checkslow") == 0) failed_case(TRUE);
    else if (strcmp(mode, "oversize") == 0 || strcmp(mode, "chunked") == 0)
        transport_case(G_IO_ERROR_MESSAGE_TOO_LARGE);
    else if (strcmp(mode, "slow") == 0) transport_case(G_IO_ERROR_TIMED_OUT);
    else if (strcmp(mode, "redirect") == 0) transport_case(-1);
    else if (strcmp(mode, "guards") == 0) guards_case();
    else if (strcmp(mode, "simulation") == 0) simulation_case();
    else if (strcmp(mode, "startup") == 0) startup_case();
    else if (strcmp(mode, "queued") == 0) queued_case(TRUE);
    else if (strcmp(mode, "preloadprefs") == 0) queued_case(FALSE);
    else if (strcmp(mode, "coldexit") == 0) cold_exit_case();
    else g_assert_not_reached();
    return 0;
}
