/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <dirent.h>
#include <sys/stat.h>
#include <errno.h>
#include <stdio.h>
#ifdef __APPLE__
#include <sys/acl.h>
#include <membership.h>
#endif
#ifdef __linux__
#include <sys/syscall.h>
#endif
/* The helper only sees a private working directory. Send aliases retain the
 * original protocol filename while resolving to the inherited source fd. */
static void transfer_child_setup(gpointer unused)
{
    (void)unused;
    if (fchdir(4)) _exit(127);
}
static gboolean files_error(GError **error, const char *message)
{
    g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno), "%s: %s", message, g_strerror(errno));
    return FALSE;
}
static gboolean directory_empty(int fd, GError **error)
{
    int copy = openat(fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR *dir = copy < 0 ? NULL : fdopendir(copy);
    if (!dir) { if (copy >= 0) close(copy); return files_error(error, "Cannot read receive directory"); }
    gboolean empty = TRUE; struct dirent *entry; errno = 0;
    while ((entry = readdir(dir))) {
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) { empty = FALSE; break; }
    }
    int saved = errno; closedir(dir); errno = saved;
    if (saved) return files_error(error, "Cannot read receive directory");
    if (!empty) g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "Choose an empty receive directory to protect existing files");
    return empty;
}
/* Darwin ACLs can grant rights beyond the mode bits. A parent can be
 * searchable/readable; the helper's private working directory cannot. */
static gboolean stage_acl_safe(int fd, gboolean private_child)
{
#ifdef __APPLE__
    acl_t acl = acl_get_fd_np(fd, ACL_TYPE_EXTENDED);
    if (!acl) return errno == ENOTSUP || errno == EOPNOTSUPP || errno == ENOATTR || errno == ENOENT;
    uuid_t owner, everyone;
    if (mbr_uid_to_uuid(geteuid(), owner)) { acl_free(acl); return FALSE; }
    gboolean have_everyone =
        mbr_identifier_to_uuid(ID_TYPE_GROUPNAME, "everyone", sizeof "everyone", everyone) == 0;
    g_autoptr(GHashTable) denied = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    acl_permset_mask_t allowed = 0, denied_all = 0;
    acl_entry_t entry;
    gboolean safe = FALSE;
    int next = ACL_FIRST_ENTRY;
    while (acl_get_entry(acl, next, &entry) == 0) {
        next = ACL_NEXT_ENTRY;
        acl_flagset_t flags;
        acl_tag_t tag;
        acl_permset_mask_t rights;
        if (acl_get_flagset_np(entry, &flags)) goto done;
        int inherit_only = acl_get_flag_np(flags, ACL_ENTRY_ONLY_INHERIT);
        if (inherit_only < 0) goto done;
        if (inherit_only) continue;
        if (acl_get_tag_type(entry, &tag) || acl_get_permset_mask_np(entry, &rights)) goto done;
        void *principal = acl_get_qualifier(entry);
        if (!principal) goto done;
        gboolean own = uuid_compare(principal, owner) == 0;
        gboolean all = have_everyone && uuid_compare(principal, everyone) == 0;
        uuid_string_t key;
        uuid_unparse(principal, key);
        acl_free(principal);
        if (own) continue;
        guint64 *blocked = g_hash_table_lookup(denied, key);
        if (!blocked) {
            blocked = g_new0(guint64, 1);
            g_hash_table_insert(denied, g_strdup(key), blocked);
        }
        if (tag == ACL_EXTENDED_DENY) {
            *blocked |= rights;
            if (all) denied_all |= rights;
        } else if (tag == ACL_EXTENDED_ALLOW) {
            allowed |= rights & ~(*blocked | denied_all);
        } else goto done;
    }
    if (errno != EINVAL && errno != ENOENT) goto done;
    acl_permset_mask_t unsafe = ACL_ADD_FILE | ACL_ADD_SUBDIRECTORY | ACL_DELETE_CHILD |
        ACL_DELETE | ACL_WRITE_SECURITY | ACL_CHANGE_OWNER;
    if (private_child) unsafe |= ACL_SEARCH | ACL_LIST_DIRECTORY;
    safe = !(allowed & unsafe);
done:
    acl_free(acl);
    return safe;
#else
    (void)fd; (void)private_child;
    return TRUE;
#endif
}
static gboolean stage_parent_safe(int fd)
{
    struct stat st;
    if (fstat(fd, &st) || !S_ISDIR(st.st_mode) || !stage_acl_safe(fd, FALSE)) return FALSE;
    /* A sticky directory protects our owned entry from other writers, except
     * its owner; only trust ourselves and root in that role. */
    if ((st.st_mode & S_ISVTX) && (st.st_uid == geteuid() || st.st_uid == 0)) return TRUE;
    return st.st_uid == geteuid() && !(st.st_mode & 0022);
}
static gboolean stage_matches(TioTransfer *t)
{
    struct stat fd, entry;
    return t->stage_fd >= 0 && t->stage_parent_fd >= 0 && t->stage_name &&
        !fstat(t->stage_fd, &fd) && S_ISDIR(fd.st_mode) &&
        !fstatat(t->stage_parent_fd, t->stage_name, &entry, AT_SYMLINK_NOFOLLOW) &&
        fd.st_dev == entry.st_dev && fd.st_ino == entry.st_ino;
}
static gboolean stage_is_private(TioTransfer *t)
{
    struct stat st;
    return stage_matches(t) && stage_parent_safe(t->stage_parent_fd) &&
        !fstat(t->stage_fd, &st) && st.st_uid == geteuid() &&
        (st.st_mode & 0777) == 0700 && stage_acl_safe(t->stage_fd, TRUE);
}
static void discard_stage(TioTransfer *t)
{
    /* Never unlink a replacement, even an empty directory. In an unsafe
     * non-sticky shared parent even an identity check cannot close that race. */
    if (stage_matches(t) && stage_parent_safe(t->stage_parent_fd))
        unlinkat(t->stage_parent_fd, t->stage_name, AT_REMOVEDIR);
    if (t->stage_fd >= 0) close(t->stage_fd);
    if (t->stage_parent_fd >= 0) close(t->stage_parent_fd);
    t->stage_fd = t->stage_parent_fd = -1; t->stage_private = FALSE;
    g_clear_pointer(&t->stage_name, g_free);
    g_clear_pointer(&t->stage_path, g_free);
}
static gboolean make_stage(TioTransfer *t, int parent)
{
    if (!stage_parent_safe(parent)) { errno = EACCES; return FALSE; }
    t->stage_parent_fd = fcntl(parent, F_DUPFD_CLOEXEC, 5);
    if (t->stage_parent_fd < 0) return FALSE;
    t->stage_name = g_uuid_string_random();
    if (mkdirat(parent, t->stage_name, 0700)) return FALSE;
    t->stage_fd = openat(parent, t->stage_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    if (!stage_matches(t) || fstat(t->stage_fd, &st) || st.st_uid != geteuid()) { errno = EACCES; return FALSE; }
    if (fchmod(t->stage_fd, 0700) || !stage_is_private(t)) { errno = EACCES; return FALSE; }
    t->stage_private = TRUE; return TRUE;
}
static gboolean prepare_files(TioTransfer *t, const char *path, GError **error)
{
    t->stage_parent_fd = -1;
    t->file_fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | (t->receive ? O_DIRECTORY : 0));
    struct stat info;
    if (t->file_fd < 0) return files_error(error, "Cannot open transfer path");
    if (fstat(t->file_fd, &info) || (t->receive ? !S_ISDIR(info.st_mode) : !S_ISREG(info.st_mode))) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Choose a regular send file or receive directory"); return FALSE;
    }
    if (t->receive && !directory_empty(t->file_fd, error)) return FALSE;
    if (!t->receive || !make_stage(t, t->file_fd)) {
        discard_stage(t);
        /* A filesystem with synthetic permissions must not host the receiver.
         * Anchor normal task tmp before creating and checking its private child. */
        int parent = open(g_get_tmp_dir(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        gboolean ok = parent >= 0 && make_stage(t, parent);
        int saved = errno;
        if (parent >= 0) close(parent);
        errno = saved;
        if (!ok) return files_error(error, "Cannot create private transfer staging directory");
        t->stage_path = g_build_filename(g_get_tmp_dir(), t->stage_name, NULL);
    }
    if (!t->receive && symlinkat("/dev/fd/3", t->stage_fd, t->basename)) return files_error(error, "Cannot prepare send file");
    return TRUE;
}
static int exclusive_rename(int from, const char *name, int to)
{
#ifdef __APPLE__
    return renameatx_np(from, name, to, name, RENAME_EXCL);
#elif defined(__linux__) && defined(SYS_renameat2)
    return syscall(SYS_renameat2, from, name, to, name, 1 /* RENAME_NOREPLACE */);
#else
    (void)from; (void)name; (void)to; errno = ENOSYS; return -1;
#endif
}
static gboolean publication_unsupported(int code)
{
    return code == EXDEV || code == EPERM || code == EOPNOTSUPP || code == ENOTSUP ||
        code == ENOSYS || code == EINVAL || code == EMLINK;
}
static gboolean copy_received(TioTransfer *t, const char *name, const struct stat *expected, GError **error)
{
    int source = openat(t->stage_fd, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    if (source < 0) return files_error(error, "Cannot open received file");
    if (fstat(source, &st) || !S_ISREG(st.st_mode) ||
        st.st_dev != expected->st_dev || st.st_ino != expected->st_ino) {
        close(source); errno = EINVAL; return files_error(error, "Received file changed");
    }
    int target = openat(t->file_fd, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (target < 0) { int saved = errno; close(source); errno = saved; return files_error(error, "Cannot publish received file (existing files are protected)"); }
    char buffer[65536]; gboolean ok = TRUE;
    for (;;) {
        ssize_t size = read(source, buffer, sizeof buffer);
        if (size < 0 && errno == EINTR) continue;
        if (size < 0) { ok = FALSE; break; }
        if (!size) break;
        ssize_t offset = 0;
        while (offset < size) {
            ssize_t written = write(target, buffer + offset, size - offset);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) { if (!written) errno = EIO; ok = FALSE; break; }
            offset += written;
        }
        if (!ok) break;
    }
    int saved = errno;
    if (close(target) && ok) { ok = FALSE; saved = errno; }
    close(source); errno = saved;
    /* On failure keep the partial file. Unlinking by name in a shared directory
     * could remove a foreign replacement; the complete source remains staged. */
    return ok || files_error(error, "Cannot copy received file (partial destination retained)");
}
static gboolean publish_files(TioTransfer *t, GError **error)
{
    if (!t->receive) return TRUE;
    if (t->files_published) { errno = EEXIST; return files_error(error, "Received files already published"); }
    if (!t->stage_private || !stage_is_private(t)) { errno = EACCES; return files_error(error, "Receive staging is no longer private"); }
    int copy = openat(t->stage_fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR *dir = copy < 0 ? NULL : fdopendir(copy);
    if (!dir) { if (copy >= 0) close(copy); return files_error(error, "Cannot read received files"); }
    gboolean ok = TRUE; struct dirent *entry; errno = 0;
    while ((entry = readdir(dir))) {
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        struct stat info;
        if (fstatat(t->stage_fd, name, &info, AT_SYMLINK_NOFOLLOW) || !S_ISREG(info.st_mode)) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Receive staging contains a non-regular file"); ok = FALSE; break;
        }
        /* Keep hard-link publication where available; neither exclusive rename
         * nor the final O_EXCL copy may replace an existing destination. */
        if (t->stage_path) {
            if (!copy_received(t, name, &info, error)) { ok = FALSE; break; }
        } else if (linkat(t->stage_fd, name, t->file_fd, name, 0)) {
            if (!publication_unsupported(errno)) { ok = files_error(error, "Cannot publish received file (existing files are protected)"); break; }
            if (exclusive_rename(t->stage_fd, name, t->file_fd)) {
                if (!publication_unsupported(errno)) { ok = files_error(error, "Cannot publish received file (existing files are protected)"); break; }
                if (!copy_received(t, name, &info, error)) { ok = FALSE; break; }
            }
        }
        errno = 0;
    }
    if (ok && errno) ok = files_error(error, "Cannot enumerate received files");
    closedir(dir);
    if (ok) t->files_published = TRUE;
    return ok;
}
static void cleanup_files(TioTransfer *t)
{
    if (t->stage_fd >= 0 && t->stage_private && stage_is_private(t) && !t->keep_stage) {
        int copy = openat(t->stage_fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        DIR *dir = copy < 0 ? NULL : fdopendir(copy);
        if (dir) {
            struct dirent *entry;
            while ((entry = readdir(dir)))
                if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) unlinkat(t->stage_fd, entry->d_name, 0);
            closedir(dir);
        } else if (copy >= 0) close(copy);
    }
    if (!t->keep_stage) discard_stage(t);
    else {
        if (t->stage_fd >= 0) close(t->stage_fd);
        if (t->stage_parent_fd >= 0) close(t->stage_parent_fd);
    }
    if (t->file_fd >= 0) close(t->file_fd);
    t->stage_fd = t->file_fd = t->stage_parent_fd = -1;
    g_clear_pointer(&t->stage_name, g_free); g_clear_pointer(&t->stage_path, g_free); g_clear_pointer(&t->basename, g_free);
}
