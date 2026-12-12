/* SPDX-License-Identifier: GPL-3.0-only */
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#include "capture_retention.h"
#include "app_catalog.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#ifndef G_OS_WIN32
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#ifdef __APPLE__
#include <membership.h>
#include <sys/acl.h>

/* Inspect effective ACEs, not the presence of an ACL: normal inherited read
 * grants and deny-delete entries do not make a directory shared-writable.
 * Different groups can overlap, so their still-allowed rights are combined
 * conservatively. Earlier denies for the same principal/everyone win. */
static int acl_external_write(int fd)
{
    acl_t acl = acl_get_fd_np(fd, ACL_TYPE_EXTENDED);
    /* Darwin also reports ENOENT for an existing fd without an extended ACL. */
    if (!acl) return errno == ENOTSUP || errno == EOPNOTSUPP || errno == ENOATTR || errno == ENOENT ? 0 : -1;
    uuid_t owner, everyone;
    int code = mbr_uid_to_uuid(geteuid(), owner);
    if (code) { acl_free(acl); errno = code; return -1; }
    gboolean universal = mbr_identifier_to_uuid(ID_TYPE_GROUPNAME, "everyone", sizeof "everyone", everyone) == 0;
    g_autoptr(GHashTable) denied = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    acl_permset_mask_t all_allowed = 0, all_denied = 0;
    acl_entry_t entry;
    int next = ACL_FIRST_ENTRY, result = -1;
    while (acl_get_entry(acl, next, &entry) == 0) {
        next = ACL_NEXT_ENTRY;
        acl_flagset_t flags; acl_tag_t tag; acl_permset_mask_t rights;
        if (acl_get_flagset_np(entry, &flags) < 0) goto done;
        int inherit_only = acl_get_flag_np(flags, ACL_ENTRY_ONLY_INHERIT);
        if (inherit_only < 0) goto done;
        if (inherit_only) continue;
        if (acl_get_tag_type(entry, &tag) < 0 || acl_get_permset_mask_np(entry, &rights) < 0) goto done;
        void *qualifier = acl_get_qualifier(entry);
        if (!qualifier) goto done;
        gboolean own = uuid_compare(qualifier, owner) == 0;
        gboolean all = universal && uuid_compare(qualifier, everyone) == 0;
        uuid_string_t key; uuid_unparse(qualifier, key); acl_free(qualifier);
        if (own) continue;
        guint64 *blocked = g_hash_table_lookup(denied, key);
        if (!blocked) {
            blocked = g_new0(guint64, 1); g_hash_table_insert(denied, g_strdup(key), blocked);
        }
        if (tag == ACL_EXTENDED_DENY) {
            *blocked |= rights;
            if (all) all_denied |= rights;
        } else if (tag == ACL_EXTENDED_ALLOW) {
            all_allowed |= rights & ~(*blocked | all_denied);
        }
    }
    if (errno != EINVAL && errno != ENOENT) goto done;
    struct stat info;
    if (fstat(fd, &info) < 0) goto done;
    const acl_permset_mask_t mutation = ACL_ADD_FILE | ACL_ADD_SUBDIRECTORY | ACL_DELETE_CHILD;
    const acl_permset_mask_t security = ACL_WRITE_SECURITY | ACL_CHANGE_OWNER;
    gboolean search = (all_allowed & ACL_SEARCH) || (info.st_mode & (S_IXGRP | S_IXOTH));
    result = (all_allowed & security) || (search && (all_allowed & mutation)) ? 1 : 0;
done:
    acl_free(acl); return result;
}
#else
static int acl_external_write(int fd) { (void)fd; return 0; }
#endif

typedef struct {
    gchar *name, *anchor;
    dev_t device;
    ino_t inode;
    guint64 size;
    gboolean header, event;
    int anchor_fd;
} RetainedPart;
struct _TioCaptureRetention {
    int parent, private_dir;
    gchar *base, *parent_path, *private_name;
    GQueue parts;
    guint64 bytes;
    gboolean private_parent, automatic_cleanup;
};

static void io_error(GError **error, const char *operation)
{
    int saved = errno;
    g_set_error(error, G_IO_ERROR, (gint)g_io_error_from_errno(saved), "%s: %s",
                TIO_CATALOG(operation), g_strerror(saved));
}
static gboolean same_file(const struct stat *info, const RetainedPart *part)
{
    return S_ISREG(info->st_mode) && info->st_dev == part->device && info->st_ino == part->inode;
}
static void part_free(RetainedPart *part)
{
    if (part->anchor_fd >= 0) close(part->anchor_fd);
    g_free(part->name); g_free(part->anchor); g_free(part);
}
static gboolean unsupported_hardlinks(int code)
{
    return code == EOPNOTSUPP || code == ENOTSUP || code == ENOSYS ||
           code == EPERM || code == EMLINK;
}
static gboolean rename_exclusive(int source_dir, const char *source,
                                 int target_dir, const char *target)
{
#ifdef __linux__
    return syscall(SYS_renameat2, source_dir, source, target_dir, target, 1U) == 0;
#elif defined(__APPLE__)
    return renameatx_np(source_dir, source, target_dir, target, RENAME_EXCL) == 0;
#else
    (void)source_dir; (void)source; (void)target_dir; (void)target;
    errno = ENOTSUP; return FALSE;
#endif
}
void tio_capture_retention_free(TioCaptureRetention *retention)
{
    if (!retention) return;
    while (!g_queue_is_empty(&retention->parts)) {
        RetainedPart *part = g_queue_pop_head(&retention->parts);
        struct stat info;
        if (part->anchor && part->anchor_fd < 0 && retention->private_dir >= 0 &&
            fstatat(retention->private_dir, part->anchor, &info, AT_SYMLINK_NOFOLLOW) == 0 &&
            same_file(&info, part))
            (void)unlinkat(retention->private_dir, part->anchor, 0);
        part_free(part);
    }
    if (retention->private_dir >= 0) {
        struct stat pinned, named, parent_now;
        if (retention->private_parent && fstat(retention->parent, &parent_now) == 0 &&
            parent_now.st_uid == geteuid() &&
            (!(parent_now.st_mode & 0022) || (parent_now.st_mode & S_ISVTX)) &&
            acl_external_write(retention->parent) == 0 &&
            fstat(retention->private_dir, &pinned) == 0 &&
            pinned.st_uid == geteuid() &&
            fstatat(retention->parent, retention->private_name, &named, AT_SYMLINK_NOFOLLOW) == 0 &&
            S_ISDIR(named.st_mode) && pinned.st_dev == named.st_dev && pinned.st_ino == named.st_ino)
            (void)unlinkat(retention->parent, retention->private_name, AT_REMOVEDIR);
        close(retention->private_dir);
    }
    if (retention->parent >= 0) close(retention->parent);
    g_free(retention->base); g_free(retention->parent_path); g_free(retention->private_name);
    g_free(retention);
}
gboolean tio_capture_retention_automatic(const TioCaptureRetention *retention)
{
    return retention && retention->automatic_cleanup;
}
TioCaptureRetention *tio_capture_retention_new(const char *base_path, GError **error)
{
    if (!base_path || !*base_path) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, TIO_CATALOG("Missing capture path"));
        return NULL;
    }
    TioCaptureRetention *retention = g_new0(TioCaptureRetention, 1);
    g_autofree gchar *uuid = NULL;
    retention->parent = retention->private_dir = -1;
    retention->base = g_path_get_basename(base_path);
    retention->parent_path = g_path_get_dirname(base_path);
    if (!strcmp(retention->base, ".") || !strcmp(retention->base, "..") ||
        !strcmp(retention->base, G_DIR_SEPARATOR_S)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, TIO_CATALOG("Invalid capture basename"));
        tio_capture_retention_free(retention); return NULL;
    }
    retention->parent = open(retention->parent_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (retention->parent < 0) goto failure;
    struct stat parent_info;
    if (fstat(retention->parent, &parent_info) < 0) goto failure;
    retention->private_parent = parent_info.st_uid == geteuid() &&
        (!(parent_info.st_mode & 0022) || (parent_info.st_mode & S_ISVTX));
    uuid = g_uuid_string_random();
    retention->private_name = g_strconcat(".tio-capture-", uuid, NULL);
    /* Some otherwise writable filesystems cannot create/protect a private
     * directory. Recording remains useful there; only expiry is unavailable. */
    if (mkdirat(retention->parent, retention->private_name, 0700) < 0) return retention;
    retention->private_dir = openat(retention->parent, retention->private_name,
                                   O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (retention->private_dir < 0) return retention;
    struct stat info;
    if (fstat(retention->private_dir, &info) < 0) return retention;
    if (info.st_uid != geteuid() || (info.st_mode & 0077)) {
        return retention;
    }
    int acl_write = acl_external_write(retention->private_dir);
    if (acl_write != 0) return retention;
    retention->automatic_cleanup = TRUE;
    return retention;
failure:
    io_error(error, "Could not pin capture retention directory");
    tio_capture_retention_free(retention); return NULL;
}
gboolean tio_capture_retention_create_named(TioCaptureRetention *retention, const char *part_name,
                                           int *fd, gchar **path, GError **error)
{
    g_return_val_if_fail(retention && fd && path, FALSE);
    if (!part_name || !*part_name || strchr(part_name, '/') || !strcmp(part_name, ".") || !strcmp(part_name, "..")) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, TIO_CATALOG("Invalid part basename")); return FALSE;
    }
    *fd = -1; *path = NULL;
    if (retention->automatic_cleanup && g_queue_get_length(&retention->parts) >= 1001) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, TIO_CATALOG("Too many retained capture parts"));
        return FALSE;
    }
    g_autofree gchar *name = g_strdup(part_name);
    int opened = openat(retention->parent, name,
                        O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (opened < 0) { io_error(error, "Could not create capture part"); return FALSE; }
    struct stat actual, linked;
    RetainedPart *part = g_new0(RetainedPart, 1);
    part->anchor_fd = -1;
    part->name = g_steal_pointer(&name);
    if (fstat(opened, &actual) < 0) goto failure;
    part->device = actual.st_dev; part->inode = actual.st_ino;
    if (!retention->automatic_cleanup) goto anchored;
    part->anchor = g_uuid_string_random();
    if (linkat(retention->parent, part->name, retention->private_dir, part->anchor, 0) < 0) {
        if (!unsupported_hardlinks(errno)) goto failure;
        /* FAT/exFAT have no hard links. Keep the actual opened inode alive
         * with one fd per retained part, bounded by the 1001-part limit and
         * the OS descriptor limit. Never weaken identity validation. */
        part->anchor_fd = fcntl(opened, F_DUPFD_CLOEXEC, 0);
        if (part->anchor_fd < 0) goto failure;
        goto anchored;
    }
    if (fstatat(retention->private_dir, part->anchor, &linked, AT_SYMLINK_NOFOLLOW) < 0) {
        int saved = errno;
        (void)unlinkat(retention->private_dir, part->anchor, 0);
        errno = saved; goto failure;
    }
    if (!same_file(&linked, part)) {
        /* This is only the extra hard link we just created, never its public
         * source. The private directory excludes concurrent other writers. */
        (void)unlinkat(retention->private_dir, part->anchor, 0);
        errno = ESTALE; goto failure;
    }
anchored:
    if (!retention->automatic_cleanup) {
        while (!g_queue_is_empty(&retention->parts)) part_free(g_queue_pop_head(&retention->parts));
        retention->bytes = 0;
    }
    g_queue_push_tail(&retention->parts, part);
    *fd = opened;
    *path = g_build_filename(retention->parent_path, part->name, NULL);
    return TRUE;
failure:
    io_error(error, "Could not anchor newly created capture part");
    close(opened); part_free(part);
    /* A public name may already have changed. Never unlink it on failure. */
    return FALSE;
}
gboolean tio_capture_retention_create(TioCaptureRetention *retention, guint serial,
                                     int *fd, gchar **path, GError **error)
{
    g_autofree gchar *name = serial ? g_strdup_printf("%s.part%04u", retention->base, serial)
                                   : g_strdup(retention->base);
    return tio_capture_retention_create_named(retention, name, fd, path, error);
}
void tio_capture_retention_forget(TioCaptureRetention *retention)
{
    while (!g_queue_is_empty(&retention->parts)) {
        RetainedPart *part = g_queue_pop_head(&retention->parts);
        struct stat info;
        if (part->anchor && part->anchor_fd < 0 && retention->private_dir >= 0 &&
            fstatat(retention->private_dir, part->anchor, &info, AT_SYMLINK_NOFOLLOW) == 0 && same_file(&info, part))
            (void)unlinkat(retention->private_dir, part->anchor, 0);
        part_free(part);
    }
    retention->bytes = 0;
}
void tio_capture_retention_written(TioCaptureRetention *retention, gsize bytes,
                                  gboolean complete_event)
{
    g_return_if_fail(retention != NULL);
    RetainedPart *part = g_queue_peek_tail(&retention->parts);
    g_return_if_fail(part != NULL);
    part->size += bytes; retention->bytes += bytes;
    if (complete_event) part->event = TRUE;
    else part->header = TRUE;
}
static gboolean expire_part(TioCaptureRetention *retention, RetainedPart *part, GError **error)
{
    struct stat info;
    if (fstatat(retention->parent, part->name, &info, AT_SYMLINK_NOFOLLOW) < 0 ||
        !same_file(&info, part)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                            TIO_CATALOG("Capture part changed or moved; retention refused"));
        return FALSE;
    }
    g_autofree gchar *quarantine = g_uuid_string_random();
    if (!rename_exclusive(retention->parent, part->name, retention->private_dir, quarantine)) {
        io_error(error, "Could not quarantine capture part"); return FALSE;
    }
    if (fstatat(retention->private_dir, quarantine, &info, AT_SYMLINK_NOFOLLOW) == 0 &&
        same_file(&info, part)) {
        if (unlinkat(retention->private_dir, quarantine, 0) < 0) {
            io_error(error, "Could not expire capture part"); return FALSE;
        }
        if (part->anchor_fd < 0 && unlinkat(retention->private_dir, part->anchor, 0) < 0) {
            io_error(error, "Could not remove capture identity anchor"); return FALSE;
        }
        return TRUE;
    }
    /* A public entry changed between the precheck and rename. Put it back
     * without overwriting a concurrently created entry. On conflict preserve
     * both entries, including the displaced one in the private directory. */
    if (rename_exclusive(retention->private_dir, quarantine, retention->parent, part->name)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                            TIO_CATALOG("Capture part changed during retention; replacement restored"));
    } else {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                    TIO_CATALOG("Capture part changed; displaced entry preserved in %s/%s/%s"),
                    retention->parent_path, retention->private_name, quarantine);
    }
    return FALSE;
}
gboolean tio_capture_retention_prune(TioCaptureRetention *retention, guint keep_files,
                                    guint64 disk_limit, GError **error)
{
    g_return_val_if_fail(retention != NULL, FALSE);
    if (!keep_files) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, TIO_CATALOG("Invalid capture retention count"));
        return FALSE;
    }
    if (!retention->automatic_cleanup) return TRUE;
    RetainedPart *latest = g_queue_peek_tail(&retention->parts);
    if (!latest || !latest->header || !latest->event) return TRUE;
    while (g_queue_get_length(&retention->parts) > 1 &&
           (g_queue_get_length(&retention->parts) > keep_files || retention->bytes > disk_limit)) {
        RetainedPart *oldest = g_queue_peek_head(&retention->parts);
        if (!expire_part(retention, oldest, error)) return FALSE;
        retention->bytes -= oldest->size;
        (void)g_queue_pop_head(&retention->parts); part_free(oldest);
    }
    return TRUE;
}
#else
struct _TioCaptureRetention { int unused; };
TioCaptureRetention *tio_capture_retention_new(const char *path, GError **error)
{
    (void)path;
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                        TIO_CATALOG("Safe capture retention requires POSIX directory descriptors"));
    return NULL;
}
void tio_capture_retention_free(TioCaptureRetention *retention) { g_free(retention); }
gboolean tio_capture_retention_automatic(const TioCaptureRetention *retention)
{ (void)retention; return FALSE; }
gboolean tio_capture_retention_create(TioCaptureRetention *retention, guint serial,
                                     int *fd, gchar **path, GError **error)
{
    (void)retention; (void)serial; *fd = -1; *path = NULL;
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, TIO_CATALOG("Safe capture creation unavailable"));
    return FALSE;
}
void tio_capture_retention_written(TioCaptureRetention *retention, gsize bytes, gboolean event)
{ (void)retention; (void)bytes; (void)event; }
gboolean tio_capture_retention_prune(TioCaptureRetention *retention, guint keep, guint64 disk, GError **error)
{
    (void)retention; (void)keep; (void)disk;
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, TIO_CATALOG("Safe capture retention unavailable"));
    return FALSE;
}
#endif
