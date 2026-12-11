/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#include "capture_retention.h"
#include <glib/gstdio.h>
#ifndef G_OS_WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef TIO_TEST_EMULATED_PERMISSIONS
#undef mkdirat
extern int mkdirat(int, const char *, mode_t);
static gboolean synthetic_public_directory;
int tio_test_mkdirat(int parent, const char *path, mode_t mode)
{
    int result = mkdirat(parent, path, mode);
    if (result == 0 && synthetic_public_directory)
        result = fchmodat(parent, path, 0777, 0);
    return result;
}
#endif
#ifdef __APPLE__
#include <membership.h>
#include <sys/acl.h>
#endif
#ifdef TIO_TEST_NO_HARDLINKS
#include <errno.h>
int tio_test_linkat(int source_dir, const char *source, int target_dir,
                    const char *target, int flags)
{
    (void)source_dir; (void)source; (void)target_dir; (void)target; (void)flags;
    errno = EOPNOTSUPP; return -1;
}
#endif

static gchar *new_fixture(void)
{
    g_autoptr(GError) error = NULL;
    gchar *directory = g_dir_make_tmp("capture-retention-XXXXXX", &error);
    g_assert_no_error(error); return directory;
}
static void remove_fixture(const char *directory)
{
    g_autoptr(GDir) dir = g_dir_open(directory, 0, NULL);
    const char *name;
    while ((name = g_dir_read_name(dir))) {
        g_autofree gchar *path = g_build_filename(directory, name, NULL);
        struct stat info;
        g_assert_cmpint(g_lstat(path, &info), ==, 0);
        if (S_ISDIR(info.st_mode)) remove_fixture(path);
        else g_assert_cmpint(g_unlink(path), ==, 0);
    }
    g_assert_cmpint(g_rmdir(directory), ==, 0);
}
static gchar *create(TioCaptureRetention *retention, guint serial, gboolean event)
{
    int fd; gchar *path = NULL; g_autoptr(GError) error = NULL;
    g_assert_true(tio_capture_retention_create(retention, serial, &fd, &path, &error));
    g_assert_no_error(error);
    g_assert_cmpint(write(fd, "header\n", 7), ==, 7);
    tio_capture_retention_written(retention, 7, FALSE);
    if (event) {
        g_assert_cmpint(write(fd, "event\n", 6), ==, 6);
        tio_capture_retention_written(retention, 6, TRUE);
    }
    g_assert_cmpint(close(fd), ==, 0);
    return path;
}
static void retention_contract(void)
{
    g_autofree gchar *directory = new_fixture();
    g_autofree gchar *base = g_build_filename(directory, "capture", NULL);
    g_autoptr(GError) error = NULL;
    TioCaptureRetention *retention = tio_capture_retention_new(base, &error);
    g_assert_no_error(error); g_assert_nonnull(retention);
    g_assert_true(tio_capture_retention_automatic(retention));
    g_autofree gchar *first = create(retention, 0, TRUE);
    g_autofree gchar *second = create(retention, 1, FALSE);
    /* A successfully opened replacement/header does not expire good data. */
    g_assert_true(tio_capture_retention_prune(retention, 1, 13, &error));
    g_assert_true(g_file_test(first, G_FILE_TEST_EXISTS));
    tio_capture_retention_written(retention, 6, TRUE);
    g_assert_true(tio_capture_retention_prune(retention, 1, 13, &error));
    g_assert_false(g_file_test(first, G_FILE_TEST_EXISTS));
    g_assert_true(g_file_test(second, G_FILE_TEST_EXISTS));
    g_autofree gchar *third = create(retention, 2, TRUE);
    /* Disk budget prunes even if the count budget is generous. */
    g_assert_true(tio_capture_retention_prune(retention, 10, 13, &error));
    g_assert_false(g_file_test(second, G_FILE_TEST_EXISTS));
    g_assert_true(g_file_test(third, G_FILE_TEST_EXISTS));
    tio_capture_retention_free(retention);
    g_autoptr(GDir) dir = g_dir_open(directory, 0, NULL);
    const char *name;
    while ((name = g_dir_read_name(dir)))
        g_assert_false(g_str_has_prefix(name, ".tio-capture-"));
    remove_fixture(directory);
}
static void replacement_preserved(void)
{
    g_autofree gchar *directory = new_fixture();
    g_autofree gchar *base = g_build_filename(directory, "capture", NULL);
    g_autofree gchar *moved = g_build_filename(directory, "user-kept-original", NULL);
    g_autoptr(GError) error = NULL;
    TioCaptureRetention *retention = tio_capture_retention_new(base, &error);
    g_assert_no_error(error);
    g_autofree gchar *first = create(retention, 0, TRUE);
    g_assert_cmpint(g_rename(first, moved), ==, 0);
    g_assert_true(g_file_set_contents(first, "user replacement", -1, &error));
    g_autofree gchar *second = create(retention, 1, TRUE);
    g_assert_false(tio_capture_retention_prune(retention, 1, 13, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_FAILED); g_clear_error(&error);
    g_autofree gchar *contents = NULL;
    g_assert_true(g_file_get_contents(first, &contents, NULL, &error));
    g_assert_cmpstr(contents, ==, "user replacement");
    g_assert_true(g_file_test(moved, G_FILE_TEST_EXISTS));
    tio_capture_retention_free(retention); remove_fixture(directory);
}
static void parent_remap(void)
{
    g_autofree gchar *directory = new_fixture();
    g_autofree gchar *parent = g_build_filename(directory, "selected", NULL);
    g_autofree gchar *moved = g_build_filename(directory, "original", NULL);
    g_assert_cmpint(g_mkdir(parent, 0700), ==, 0);
    g_autofree gchar *base = g_build_filename(parent, "capture", NULL);
    g_autoptr(GError) error = NULL;
    TioCaptureRetention *retention = tio_capture_retention_new(base, &error);
    g_assert_no_error(error);
    g_autofree gchar *first = create(retention, 0, TRUE);
    g_assert_cmpint(g_rename(parent, moved), ==, 0);
    g_assert_cmpint(g_mkdir(parent, 0700), ==, 0);
    g_assert_true(g_file_set_contents(base, "other directory", -1, &error));
    g_autofree gchar *second = create(retention, 1, TRUE);
    g_assert_true(tio_capture_retention_prune(retention, 1, 13, &error));
    g_assert_no_error(error);
    g_autofree gchar *actual = g_build_filename(moved, "capture.part0001", NULL);
    g_autofree gchar *contents = NULL;
    g_assert_true(g_file_test(actual, G_FILE_TEST_EXISTS));
    g_assert_true(g_file_get_contents(base, &contents, NULL, &error));
    g_assert_cmpstr(contents, ==, "other directory");
    tio_capture_retention_free(retention); remove_fixture(directory);
}
static void exclusive_creation(void)
{
    g_autofree gchar *directory = new_fixture();
    g_autofree gchar *base = g_build_filename(directory, "capture", NULL);
    g_autoptr(GError) error = NULL;
    g_assert_true(g_file_set_contents(base, "existing", -1, &error));
    TioCaptureRetention *retention = tio_capture_retention_new(base, &error);
    g_assert_no_error(error);
    int fd; gchar *path = NULL;
    g_assert_false(tio_capture_retention_create(retention, 0, &fd, &path, &error));
    g_assert_cmpint(fd, ==, -1); g_assert_null(path);
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
    tio_capture_retention_free(retention); remove_fixture(directory);
}
#ifdef __APPLE__
static void set_inherited_acl(const char *directory, gboolean deny_mutation, gboolean allow_mutation)
{
    uuid_t external_user;
    g_assert_cmpint(mbr_identifier_to_uuid(ID_TYPE_USERNAME, "nobody", sizeof "nobody", external_user), ==, 0);
    acl_t acl = acl_init(2); g_assert_nonnull(acl);
    for (guint pass = 0; pass < (deny_mutation ? 2U : 1U); ++pass) {
        acl_entry_t entry; acl_permset_t permissions; acl_flagset_t flags;
        gboolean deny = deny_mutation && pass == 0;
        g_assert_cmpint(acl_create_entry(&acl, &entry), ==, 0);
        g_assert_cmpint(acl_set_tag_type(entry, deny ? ACL_EXTENDED_DENY : ACL_EXTENDED_ALLOW), ==, 0);
        g_assert_cmpint(acl_set_qualifier(entry, external_user), ==, 0);
        g_assert_cmpint(acl_get_permset(entry, &permissions), ==, 0);
        g_assert_cmpint(acl_add_perm(permissions, ACL_SEARCH), ==, 0);
        g_assert_cmpint(acl_add_perm(permissions, ACL_LIST_DIRECTORY), ==, 0);
        if (deny || allow_mutation) {
            g_assert_cmpint(acl_add_perm(permissions, ACL_ADD_FILE), ==, 0);
            g_assert_cmpint(acl_add_perm(permissions, ACL_DELETE_CHILD), ==, 0);
        }
        /* Deny only mutation, leaving normal traversal/read grants intact. */
        if (deny) {
            g_assert_cmpint(acl_delete_perm(permissions, ACL_SEARCH), ==, 0);
            g_assert_cmpint(acl_delete_perm(permissions, ACL_LIST_DIRECTORY), ==, 0);
        }
        g_assert_cmpint(acl_get_flagset_np(entry, &flags), ==, 0);
        g_assert_cmpint(acl_add_flag_np(flags, ACL_ENTRY_DIRECTORY_INHERIT), ==, 0);
    }
    g_assert_cmpint(acl_set_file(directory, ACL_TYPE_EXTENDED, acl), ==, 0);
    acl_free(acl);
}
static void macos_acl(void)
{
    for (guint pass = 0; pass < 3; ++pass) {
        g_autofree gchar *directory = new_fixture();
        g_autofree gchar *base = g_build_filename(directory, "capture", NULL);
        set_inherited_acl(directory, pass == 1, pass != 0);
        g_autoptr(GError) error = NULL;
        TioCaptureRetention *retention = tio_capture_retention_new(base, &error);
        g_assert_no_error(error); g_assert_nonnull(retention);
        g_assert_cmpint(tio_capture_retention_automatic(retention), ==, pass != 2);
        g_autofree gchar *part = create(retention, 0, TRUE);
        tio_capture_retention_free(retention);
        remove_fixture(directory);
    }
}
#endif
#ifdef TIO_TEST_EMULATED_PERMISSIONS
static guint descriptor_count(void)
{
#ifdef __APPLE__
    const char *path = "/dev/fd";
#else
    const char *path = "/proc/self/fd";
#endif
    g_autoptr(GDir) directory = g_dir_open(path, 0, NULL);
    g_assert_nonnull(directory);
    guint count = 0;
    while (g_dir_read_name(directory)) ++count;
    return count;
}
static void unprotected_rotation(void)
{
    g_autofree gchar *directory = new_fixture();
    g_assert_cmpint(g_chmod(directory, 0777), ==, 0);
    g_autofree gchar *base = g_build_filename(directory, "capture", NULL);
    g_autoptr(GError) error = NULL;
    guint before = descriptor_count();
    synthetic_public_directory = TRUE;
    TioCaptureRetention *retention = tio_capture_retention_new(base, &error);
    synthetic_public_directory = FALSE;
    g_assert_no_error(error); g_assert_nonnull(retention);
    g_assert_false(tio_capture_retention_automatic(retention));
    guint active = descriptor_count();
    /* More than the automatic-mode retention cap: this path neither retains
     * historical identity fds nor accumulates the historical part queue. */
    for (guint i = 0; i < 1005; ++i) {
        g_autofree gchar *part = create(retention, i, TRUE);
        g_assert_true(tio_capture_retention_prune(retention, 1, 13, &error));
        g_assert_no_error(error);
    }
    g_assert_cmpuint(descriptor_count(), ==, active);
    g_assert_true(g_file_test(base, G_FILE_TEST_EXISTS));
    g_autofree gchar *last = g_strconcat(base, ".part1004", NULL);
    g_assert_true(g_file_test(last, G_FILE_TEST_EXISTS));
    tio_capture_retention_free(retention);
    g_assert_cmpuint(descriptor_count(), ==, before);
    remove_fixture(directory);
}
#endif
int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/capture-retention/contracts", retention_contract);
    g_test_add_func("/capture-retention/replacement", replacement_preserved);
    g_test_add_func("/capture-retention/parent-remap", parent_remap);
    g_test_add_func("/capture-retention/exclusive", exclusive_creation);
#ifdef __APPLE__
    g_test_add_func("/capture-retention/macos-acl", macos_acl);
#endif
#ifdef TIO_TEST_EMULATED_PERMISSIONS
    g_test_add_func("/capture-retention/unprotected-rotation", unprotected_rotation);
#endif
    return g_test_run();
}
#else
int main(void) { return 77; }
#endif
