/* SPDX-License-Identifier: GPL-3.0-only */
/* Standalone: compile this file without a second copy of transfer.c. */
#define linkat test_linkat
#define fchmod test_fchmod
#ifdef __APPLE__
#define renameatx_np test_renameatx_np
#else
#define syscall test_syscall
#endif
#include "../src/transfer.c"
#undef fchmod
extern int fchmod(int, mode_t);
static gboolean synthetic_permissions;
int test_fchmod(int fd, mode_t mode)
{
    if (synthetic_permissions) { synthetic_permissions = FALSE; return fchmod(fd, 0777); }
    return fchmod(fd, mode);
}
#undef linkat
extern int linkat(int, const char *, int, const char *, int);
static int publication_fault;
int test_linkat(int from, const char *source, int to, const char *target, int flags)
{
    if (publication_fault) { errno = EOPNOTSUPP; return -1; }
    return linkat(from, source, to, target, flags);
}
#ifdef __APPLE__
#undef renameatx_np
extern int renameatx_np(int, const char *, int, const char *, unsigned int);
int test_renameatx_np(int from, const char *source, int to, const char *target, unsigned int flags)
{
    if (publication_fault == 2) { errno = ENOTSUP; return -1; }
    return renameatx_np(from, source, to, target, flags);
}
#else
#undef syscall
#include <stdarg.h>
extern long syscall(long, ...);
long test_syscall(long number, ...)
{
    if (publication_fault == 2) { errno = ENOSYS; return -1; }
    va_list args; va_start(args, number);
    int from = va_arg(args, int); const char *source = va_arg(args, const char *);
    int to = va_arg(args, int); const char *target = va_arg(args, const char *);
    unsigned int flags = va_arg(args, unsigned int); va_end(args);
    return syscall(number, from, source, to, target, flags);
}
#endif
static TioTransfer *fixture(gboolean receive)
{
    TioTransfer *t=g_new0(TioTransfer,1); t->refs=1; t->receive=receive;
    t->file_fd=t->stage_fd=t->stage_parent_fd=-1; t->context=g_main_context_ref_thread_default();
    t->basename=g_strdup("firmware.bin"); return t;
}
static void file_handoff(void)
{
    g_autofree gchar *dir=g_dir_make_tmp("tf-XXXXXX",NULL);
    g_autofree gchar *path=g_build_filename(dir,"firmware.bin",NULL);
    g_assert_true(g_file_set_contents(path,"payload",7,NULL));
    TioTransfer *t=fixture(FALSE); g_assert_true(prepare_files(t,path,NULL));
    g_autoptr(GSubprocessLauncher) launcher=g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE);
    g_subprocess_launcher_take_fd(launcher,dup(t->file_fd),3);
    g_subprocess_launcher_take_fd(launcher,dup(t->stage_fd),4);
    g_subprocess_launcher_set_child_setup(launcher,transfer_child_setup,NULL,NULL);
    g_autoptr(GError) error=NULL;
    g_autofree gchar *cat = g_find_program_in_path("cat"); g_assert_nonnull(cat);
    g_autoptr(GSubprocess) process=g_subprocess_launcher_spawn(launcher,&error,cat,t->basename,NULL);
    g_assert_no_error(error); g_assert_nonnull(process);
    g_autofree gchar *output=NULL;
    g_assert_true(g_subprocess_communicate_utf8(process,NULL,NULL,&output,NULL,&error));
    g_assert_no_error(error); g_assert_true(g_subprocess_get_successful(process)); g_assert_cmpstr(output,==,"payload");
    unref(t); g_unlink(path); g_rmdir(dir);
}
static void receive_publish(void)
{
    g_autofree gchar *dir=g_dir_make_tmp("tf-XXXXXX",NULL);
    TioTransfer *t=fixture(TRUE); g_assert_true(prepare_files(t,dir,NULL));
    int fd=openat(t->stage_fd,"firmware.bin",O_CREAT|O_EXCL|O_WRONLY,0600);
    g_assert_cmpint(fd,>=,0); g_assert_cmpint(write(fd,"payload",7),==,7); close(fd);
    g_assert_true(publish_files(t,NULL));
    g_autoptr(GError) error=NULL;
    g_assert_false(publish_files(t,&error)); g_assert_error(error,G_IO_ERROR,G_IO_ERROR_EXISTS);
    unref(t);
    g_autofree gchar *path=g_build_filename(dir,"firmware.bin",NULL); g_autofree gchar *bytes=NULL;
    g_assert_true(g_file_get_contents(path,&bytes,NULL,NULL)); g_assert_cmpstr(bytes,==,"payload");
    g_unlink(path); g_rmdir(dir);
}
static void staged_file(TioTransfer *t, const char *name)
{
    int fd = openat(t->stage_fd, name, O_CREAT | O_EXCL | O_WRONLY, 0600);
    g_assert_cmpint(fd, >=, 0); g_assert_cmpint(write(fd, "payload", 7), ==, 7); close(fd);
}
static void publication_fallback(gconstpointer data)
{
    g_autofree gchar *dir = g_dir_make_tmp("tf-XXXXXX", NULL);
    TioTransfer *t = fixture(TRUE); g_assert_true(prepare_files(t, dir, NULL));
    staged_file(t, "one.bin"); staged_file(t, "two.bin");
    publication_fault = GPOINTER_TO_INT(data);
    g_assert_true(publish_files(t, NULL));
    g_autoptr(GError) error = NULL;
    g_assert_false(publish_files(t, &error)); g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
    publication_fault = 0; unref(t);
    const char *names[] = {"one.bin", "two.bin"};
    for (guint i = 0; i < G_N_ELEMENTS(names); ++i) {
        g_autofree gchar *path = g_build_filename(dir, names[i], NULL);
        g_autofree gchar *bytes = NULL;
        g_assert_true(g_file_get_contents(path, &bytes, NULL, NULL)); g_assert_cmpstr(bytes, ==, "payload");
        g_assert_cmpint(g_unlink(path), ==, 0);
    }
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}
static void fallback_collision(gconstpointer data)
{
    g_autofree gchar *dir = g_dir_make_tmp("tf-XXXXXX", NULL);
    TioTransfer *t = fixture(TRUE); g_assert_true(prepare_files(t, dir, NULL));
    staged_file(t, "firmware.bin");
    g_autofree gchar *path = g_build_filename(dir, "firmware.bin", NULL);
    g_assert_true(g_file_set_contents(path, "foreign", 7, NULL));
    publication_fault = GPOINTER_TO_INT(data);
    g_autoptr(GError) error = NULL;
    g_assert_false(publish_files(t, &error)); g_assert_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS);
    publication_fault = 0; unref(t);
    g_autofree gchar *bytes = NULL;
    g_assert_true(g_file_get_contents(path, &bytes, NULL, NULL)); g_assert_cmpstr(bytes, ==, "foreign");
    g_assert_cmpint(g_unlink(path), ==, 0); g_assert_cmpint(g_rmdir(dir), ==, 0);
}
static void staging_replacement(void)
{
    g_autofree gchar *dir = g_dir_make_tmp("tf-XXXXXX", NULL);
    g_assert_cmpint(g_chmod(dir, 01777), ==, 0);
    TioTransfer *t = fixture(TRUE); g_assert_true(prepare_files(t, dir, NULL));
    g_assert_null(t->stage_path); g_assert_true(stage_parent_safe(t->stage_parent_fd));
    g_autofree gchar *name = g_strdup(t->stage_name);
    g_assert_cmpint(renameat(t->file_fd, name, t->file_fd, "saved"), ==, 0);
    g_assert_cmpint(mkdirat(t->file_fd, name, 0700), ==, 0);
    /* An empty foreign replacement is the important rmdir regression. */
    g_autoptr(GError) error = NULL;
    g_assert_false(publish_files(t, &error));
    unref(t);
    g_autofree gchar *replacement = g_build_filename(dir, name, NULL);
    g_assert_true(g_file_test(replacement, G_FILE_TEST_IS_DIR));
    g_autofree gchar *saved = g_build_filename(dir, "saved", NULL);
    g_assert_cmpint(g_rmdir(replacement), ==, 0); g_assert_cmpint(g_rmdir(saved), ==, 0); g_assert_cmpint(g_rmdir(dir), ==, 0);
}
static void shared_parent_staging(void)
{
    g_autofree gchar *dir = g_dir_make_tmp("tf-XXXXXX", NULL);
    g_assert_cmpint(g_chmod(dir, 0777), ==, 0);
    TioTransfer *t = fixture(TRUE); g_assert_true(prepare_files(t, dir, NULL));
    g_assert_nonnull(t->stage_path); g_assert_true(stage_is_private(t));
    staged_file(t, "firmware.bin"); g_assert_true(publish_files(t, NULL)); unref(t);
    g_autofree gchar *path = g_build_filename(dir, "firmware.bin", NULL);
    g_assert_cmpint(g_unlink(path), ==, 0); g_assert_cmpint(g_rmdir(dir), ==, 0);
}
static void sticky_parent_staging(void)
{
    g_autofree gchar *dir = g_dir_make_tmp("tf-XXXXXX", NULL);
    g_assert_cmpint(g_chmod(dir, 01777), ==, 0);
    TioTransfer *t = fixture(TRUE); g_assert_true(prepare_files(t, dir, NULL));
    g_assert_null(t->stage_path); g_assert_true(stage_is_private(t));
    unref(t); g_assert_cmpint(g_rmdir(dir), ==, 0);
}
static void synthetic_staging_permissions(void)
{
    g_autofree gchar *dir = g_dir_make_tmp("tf-XXXXXX", NULL);
    TioTransfer *t = fixture(TRUE);
    /* The selected filesystem claims chmod success but retains public bits. */
    synthetic_permissions = TRUE;
    g_assert_true(prepare_files(t, dir, NULL));
    g_assert_nonnull(t->stage_path); g_assert_true(stage_is_private(t));
    g_assert_true(directory_empty(t->file_fd, NULL));
    staged_file(t, "firmware.bin"); g_assert_true(publish_files(t, NULL));
    struct stat source, target;
    g_assert_cmpint(fstatat(t->stage_fd, "firmware.bin", &source, 0), ==, 0);
    g_assert_cmpint(fstatat(t->file_fd, "firmware.bin", &target, 0), ==, 0);
    g_assert_cmpuint(source.st_nlink, ==, 1);
    g_assert_true(source.st_dev != target.st_dev || source.st_ino != target.st_ino);
    unref(t);
    g_autofree gchar *path = g_build_filename(dir, "firmware.bin", NULL);
    g_assert_cmpint(g_unlink(path), ==, 0); g_assert_cmpint(g_rmdir(dir), ==, 0);
}
static void staging_permissions(void)
{
    g_autofree gchar *dir = g_dir_make_tmp("tf-XXXXXX", NULL);
    TioTransfer *t = fixture(TRUE); g_assert_true(prepare_files(t, dir, NULL));
    g_assert_true(stage_is_private(t));
    g_assert_cmpint(fchmod(t->stage_fd, 0777), ==, 0);
    g_autoptr(GError) error = NULL;
    g_assert_false(publish_files(t, &error));
    g_assert_cmpint(fchmod(t->stage_fd, 0700), ==, 0);
    unref(t); g_assert_cmpint(g_rmdir(dir), ==, 0);
}
#ifdef __APPLE__
static void staging_acl(void)
{
    g_autofree gchar *dir = g_dir_make_tmp("tf-XXXXXX", NULL);
    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    g_assert_cmpint(fd, >=, 0);
    g_assert_true(stage_acl_safe(fd, TRUE)); /* No ACL on a newly created directory. */
    acl_t acl = acl_init(0);
    g_assert_nonnull(acl); g_assert_cmpint(acl_set_fd_np(fd, acl, ACL_TYPE_EXTENDED), ==, 0); acl_free(acl);
    g_assert_true(stage_acl_safe(fd, TRUE));
    /* A foreign principal may list the parent but cannot inspect the stage. */
    acl = acl_init(1); g_assert_nonnull(acl);
    acl_entry_t entry; acl_permset_t perms;
    const unsigned char root_uuid[16] = {0xff,0xff,0xee,0xee,0xdd,0xdd,0xcc,0xcc,0xbb,0xbb,0xaa,0xaa,0,0,0,0};
    g_assert_cmpint(acl_create_entry(&acl, &entry), ==, 0);
    g_assert_cmpint(acl_set_tag_type(entry, ACL_EXTENDED_ALLOW), ==, 0);
    g_assert_cmpint(acl_set_qualifier(entry, root_uuid), ==, 0);
    g_assert_cmpint(acl_get_permset(entry, &perms), ==, 0);
    g_assert_cmpint(acl_add_perm(perms, ACL_READ_DATA), ==, 0);
    g_assert_cmpint(acl_set_permset(entry, perms), ==, 0);
    g_assert_cmpint(acl_set_fd_np(fd, acl, ACL_TYPE_EXTENDED), ==, 0); acl_free(acl);
    g_assert_false(stage_acl_safe(fd, TRUE));
    g_assert_true(stage_acl_safe(fd, FALSE));
    acl = acl_get_fd_np(fd, ACL_TYPE_EXTENDED);
    g_assert_nonnull(acl);
    g_assert_cmpint(acl_get_entry(acl, ACL_FIRST_ENTRY, &entry), ==, 0);
    g_assert_cmpint(acl_set_tag_type(entry, ACL_EXTENDED_DENY), ==, 0);
    g_assert_cmpint(acl_set_fd_np(fd, acl, ACL_TYPE_EXTENDED), ==, 0); acl_free(acl);
    g_assert_true(stage_acl_safe(fd, TRUE));
    acl = acl_init(0); g_assert_cmpint(acl_set_fd_np(fd, acl, ACL_TYPE_EXTENDED), ==, 0); acl_free(acl);
    close(fd); g_assert_cmpint(g_rmdir(dir), ==, 0);
}
#endif
static void private_context_timeout(void)
{
    g_autofree gchar *program=g_find_program_in_path("sz");
    if (!program) { g_test_skip("lrzsz unavailable"); return; }
    g_autofree gchar *dir=g_dir_make_tmp("tf-XXXXXX",NULL);
    g_autofree gchar *path=g_build_filename(dir,"data.bin",NULL);
    g_autofree gchar *socket_path=g_build_filename(dir,"s",NULL);
    g_assert_true(g_file_set_contents(path,"data",4,NULL));
    g_autoptr(GSocketListener) listener=g_socket_listener_new();
    g_autoptr(GSocketAddress) address=g_unix_socket_address_new(socket_path);
    g_assert_true(g_socket_listener_add_address(listener,address,G_SOCKET_TYPE_STREAM,G_SOCKET_PROTOCOL_DEFAULT,NULL,NULL,NULL));
    GMainContext *context=g_main_context_new(); g_main_context_push_thread_default(context);
    TioTransfer *t=tio_transfer_start(socket_path,path,2,FALSE,1,NULL); g_assert_nonnull(t);
    gint64 deadline=g_get_monotonic_time()+5*G_TIME_SPAN_SECOND;
    while (tio_transfer_active(t) && g_get_monotonic_time()<deadline) {
        while (g_main_context_iteration(context,FALSE)) {} g_usleep(1000);
    }
    g_assert_false(tio_transfer_active(t)); g_assert_false(tio_transfer_success(t));
    g_assert_nonnull(strstr(tio_transfer_status(t),"timed out")); tio_transfer_free(t);
    while (g_main_context_iteration(context,FALSE)) {}
    g_main_context_pop_thread_default(context); g_main_context_unref(context);
    g_socket_listener_close(listener); g_unlink(socket_path); g_unlink(path); g_rmdir(dir);
}
int main(int argc,char **argv)
{
    g_test_init(&argc,&argv,NULL);
    g_test_add_func("/transfer/descriptor-handoff",file_handoff);
    g_test_add_func("/transfer/publish-no-replace",receive_publish);
    g_test_add_func("/transfer/private-context-timeout",private_context_timeout);
    g_test_add_data_func("/transfer/rename-no-links", GINT_TO_POINTER(1), publication_fallback);
    g_test_add_data_func("/transfer/copy-no-links", GINT_TO_POINTER(2), publication_fallback);
    g_test_add_data_func("/transfer/rename-collision", GINT_TO_POINTER(1), fallback_collision);
    g_test_add_data_func("/transfer/copy-collision", GINT_TO_POINTER(2), fallback_collision);
    g_test_add_func("/transfer/staging-replacement", staging_replacement);
    g_test_add_func("/transfer/shared-parent-staging", shared_parent_staging);
    g_test_add_func("/transfer/staging-permissions", staging_permissions);
#ifdef __APPLE__
    g_test_add_func("/transfer/staging-acl", staging_acl);
#endif
    g_test_add_func("/transfer/synthetic-staging-permissions", synthetic_staging_permissions);
    g_test_add_func("/transfer/sticky-parent-staging", sticky_parent_staging);
    return g_test_run();
}
