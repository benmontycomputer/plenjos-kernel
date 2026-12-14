#include "vfs/vfs.h"

#include "kernel.h" // for _KERNEL_FSCACHE_CHECK_LOCKS
#include "lib/kmalloc.h"
#include "lib/mode.h"
#include "lib/stdio.h"
#include "plenjos/errno.h"
#include "plenjos/syscall.h"
#include "vfs/kernelfs.h"

#include <stdint.h>

// Creates a regular file. Only the lower 12 bits of mode are honored (the rwxrwxrwx and special bits).
// Unlike other functions, this actually handles allocation of the fscache_node_t.
// If out isn't passed as NULL and the function succeeds, the resulting node is read-locked.
static int vfs_creatat(fscache_node_t *parent, const char *name, struct kstat stat, fscache_node_t **out);

void vfs_init() {
    kernelfs_init();
    fscache_init();
}

int vfs_handle_ref(vfs_handle_t *handle) {
    return atomic_fetch_add(&handle->ref_cnt, 1);
}

// Equivalent to vfs_handle_unref
int vfs_close(vfs_handle_t *f) {
    if (!f) {
        return -EINVAL;
    }

    int old_refs = atomic_fetch_sub(&f->ref_cnt, 1);
    if (old_refs > 1) {
        return 0;
    }

    fscache_node_t *backing_node = f->backing_node;
    int res;

    if (backing_node == NULL || backing_node->fsops == NULL || backing_node->fsops->close == NULL) {
        res = 0;
    } else {
        res = f->backing_node->fsops->close(f);
    }

    if (backing_node) {
        fscache_node_unref(f->backing_node);
    }

    kfree_heap(f);

    return res;
}

ssize_t vfs_read(vfs_handle_t *f, void *buf, size_t len) {
    if (!f) {
        return -EINVAL;
    }

    if ((f->access & ACCESS_READ) == 0) {
        return -EACCES;
    }

    if (f->backing_node == NULL) {
        printf("vfs_read: backing_node is NULL\n");
        return -EIO;
    }

    if (f->backing_node->fsops == NULL) {
        printf("vfs_read: fsops is NULL\n");
        return -EIO;
    }

    if (f->backing_node->fsops->read == NULL) {
        printf("vfs_read: read function is NULL\n");
        return -EIO;
    }

    if (len > SSIZE_MAX) {
        return -EINVAL;
    }

    return f->backing_node->fsops->read(f, buf, len);
}

ssize_t vfs_write(vfs_handle_t *f, const void *buf, size_t len) {
    if (!f) {
        return -EINVAL;
    }

    if ((f->access & ACCESS_WRITE) == 0) {
        return -EACCES;
    }

    if (f->backing_node == NULL) {
        printf("vfs_write: backing_node is NULL\n");
        return -EIO;
    }

    if (f->backing_node->fsops == NULL) {
        printf("vfs_write: fsops is NULL\n");
        return -EIO;
    }

    if (f->backing_node->fsops->write == NULL) {
        return -EROFS;
    }

    if (len > SSIZE_MAX) {
        return -EINVAL;
    }

    return f->backing_node->fsops->write(f, buf, len);
}

bool vfs_node_is_read_only(const fscache_node_t *node) {
    if (S_ISDIR(node->stat.mode)) {
        return !(node->fsops && node->fsops->create_child);
    }
    if (S_ISREG(node->stat.mode)) {
        return !(node->fsops && node->fsops->write);
    }

    // Devices and the like can be written to even on a read-only filesystem
    return false;
}

int vfs_truncate(vfs_handle_t *f, off_t length) {
    if (!f) {
        return -EINVAL;
    }

    if (f->backing_node == NULL || f->backing_node->fsops == NULL) {
        return -EIO;
    }

    if (S_ISDIR(f->backing_node->stat.mode)) {
        return -EISDIR;
    }

    if ((f->access & ACCESS_WRITE) == 0) {
        return -EBADF;
    }

    if (f->backing_node->fsops->truncate == NULL) {
        return -EROFS;
    }

    return f->backing_node->fsops->truncate(f, length);
}

off_t vfs_seek(vfs_handle_t *f, off_t offset, vfs_seek_whence_t whence) {
    if (!f) {
        return -EINVAL;
    }

    if (f->backing_node == NULL || f->backing_node->fsops == NULL || f->backing_node->fsops->seek == NULL) {
        return -EIO;
    }

    return f->backing_node->fsops->seek(f, offset, whence);
}

// Helper function to create a vfs_handle_t; DOES NOT check permissions. out MUST NOT be NULL. Fscache node must be
// locked.
int vfs_helper_create_handle(fscache_node_t *node, access_t access, vfs_handle_flags_t flags, vfs_handle_t **out) {
#ifdef _KERNEL_FSCACHE_CHECK_LOCKS
    if (!rw_lock_is_some_locked(&node->rwlock)) {
        kout(KERNEL_PANIC, "vfs_helper_create_handle(): node must already be locked!\n");
    }
#endif
    if (!node) {
        return -EINVAL;
    }

    vfs_handle_t *handle = (vfs_handle_t *)kmalloc_heap(sizeof(vfs_handle_t));
    if (!handle) {
        return -ENOMEM;
    }
    memset(handle, 0, sizeof(vfs_handle_t));

    handle->backing_node = node;
    fscache_node_ref(node);

    handle->access  = access;
    handle->ref_cnt = 1;
    handle->flags   = flags;

    // TODO: implement this properly?
    memset(handle->instance_data, 0, sizeof(handle->instance_data));
    *out = handle;

    // No final lock check needed; that's done in fscache_node_ref

    return 0;
}

static inline fscache_node_t *vfs_at_get_node(vfs_handle_t *at, const char *path, const char *func) {
    if (path[0] == '/') {
        // Absolute path
        return NULL;
    }
    fscache_node_t *res = at ? at->backing_node : NULL;
    if (at && !res) {
        panic("%s(): at is not NULL but its backing node is!\n", func);
    }
    return res;
}

// If out is NULL, we just check for existence and permissions
// Permissions are ONLY checked upon file opening
// TODO: implement groups
// TODO: do we want SYSCALL_OPEN_FLAG_EX to actually be a valid flag?
// TODO: check if the functions in request flags are defined under ops, not just whether permissions are correct
int vfs_openat(vfs_handle_t *at, const char *path, syscall_open_flags_t flags, mode_t mode_if_create, uid_t uid,
               vfs_handle_t **out) {
    if (!path) {
        return -EINVAL;
    }

    if (path[0] == '\0') return -ENOENT;
    if (path[0] != '/' && !at) {
        return -EINVAL;
    }

    fscache_node_t *at_node = vfs_at_get_node(at, path, "vfs_openat");

    int res = 0;

    if ((flags & SYSCALL_OPEN_FLAG_CREATE) && (flags & SYSCALL_OPEN_FLAG_DIRECTORY)) {
        // Invalid combination of flags
        return -EINVAL;
    }

    if (flags & (0xFFFFDF80)) {
        kout(KERNEL_WARN, "flags %x not fully implemented!\n", flags);
        return -EINVAL;
    }

    vfs_handle_flags_t handle_flags = 0;
    if (flags & SYSCALL_OPEN_FLAG_APPEND) handle_flags |= VFS_APPEND;
    if (flags & SYSCALL_OPEN_FLAG_NONBLOCK) handle_flags |= VFS_NONBLOCK;

    // First, find the fscache node
    fscache_node_t *node = NULL;
    res                  = fscache_request_node(at_node, path, uid, &node);

    if (res == FSCACHE_REQUEST_NODE_ONE_LEVEL_AWAY) {
        // The node doesn't exist, but its parent does. If the CREATE flag is set, create it.
        if (flags & SYSCALL_OPEN_FLAG_CREATE) {
            // We've already checked that the DIRECTORY flag is not set alongside CREATE
            access_t actual_access = access_check(node->stat.mode, node->stat.uid, node->stat.gid, uid);
            if (!(actual_access & ACCESS_WRITE) || !(actual_access & ACCESS_EXECUTE)) {
                res = -EACCES;
                goto cleanup_and_return;
            }

            const char *p          = path;
            const char *last_slash = NULL;
            while (*p != '\0') {
                if (*p == '/') {
                    last_slash = p;
                }
                p++;
            }

            last_slash = last_slash ? last_slash + 1 : path;

            fscache_node_t *new_node = NULL;
            /* TODO: use egid instead */
            struct kstat stat        = { .uid = uid, .gid = 0, .mode = (mode_if_create & ~S_IFMT) | S_IFREG };
            // This function properly masks the mode; we don't have to do that here.
            res                      = vfs_creatat(node, last_slash, stat, &new_node);

            if (res < 0) {
                goto cleanup_and_return;
            }

            access_t handle_access = 0;
            if (flags & SYSCALL_OPEN_FLAG_READ) {
                handle_access |= ACCESS_READ;
            }
            if (flags & SYSCALL_OPEN_FLAG_WRITE) {
                handle_access |= ACCESS_WRITE;
            }
            if (flags & SYSCALL_OPEN_FLAG_EX) {
                handle_access |= ACCESS_EXECUTE;
            }

            if (out) {
                res = vfs_helper_create_handle(new_node, handle_access, handle_flags, out);
            }

            _fscache_release_node_readable(new_node);

            goto cleanup_and_return;
        } else {
            res = -ENOENT;
            goto cleanup_and_return;
        }
    } else if (res == 0) {
        if ((flags & SYSCALL_OPEN_FLAG_CREATE) && (flags & SYSCALL_OPEN_FLAG_EXCL)) {
            res = -EEXIST;
            goto cleanup_and_return;
        }

        if ((flags & SYSCALL_OPEN_FLAG_DIRECTORY) && !S_ISDIR(node->stat.mode)) {
            res = -ENOTDIR;
            goto cleanup_and_return;
        }

        // Checked before permissions, so that this is what gets reported if both apply
        if ((flags & SYSCALL_OPEN_FLAG_WRITE) && vfs_node_is_read_only(node)) {
            res = -EROFS;
            goto cleanup_and_return;
        }

        access_t actual_access = access_check(node->stat.mode, node->stat.uid, node->stat.gid, uid);
        access_t handle_access = 0;

        if (flags & SYSCALL_OPEN_FLAG_READ) {
            if (!(actual_access & ACCESS_READ)) {
                res = -EACCES;
                goto cleanup_and_return;
            }

            handle_access |= ACCESS_READ;
        }

        if (flags & SYSCALL_OPEN_FLAG_WRITE) {
            if (!(actual_access & ACCESS_WRITE)) {
                res = -EACCES;
                goto cleanup_and_return;
            }

            handle_access |= ACCESS_WRITE;
        }

        if (flags & SYSCALL_OPEN_FLAG_EX) {
            if (!(actual_access & ACCESS_EXECUTE)) {
                res = -EACCES;
                goto cleanup_and_return;
            }

            handle_access |= ACCESS_EXECUTE;
        }

        if (out) {
            res = vfs_helper_create_handle(node, handle_access, handle_flags, out);
        }

        goto cleanup_and_return;
    } else {
        goto cleanup_and_return;
    }

cleanup_and_return:
    if (node) {
        _fscache_release_node_readable(node);
    }
    return res;
}

// Internal use only
static int vfs_creatat(fscache_node_t *parent, const char *name, struct kstat stat, fscache_node_t **out) {
    if (!parent || !name) {
        return -EINVAL;
    }

    if (parent->fsops == NULL || parent->fsops->create_child == NULL) {
        printf("vfs_creatat: file system doesn't support create_child\n");
        return -EROFS;
    }

    fscache_node_t *new_node = fscache_allocate_node();
    if (!new_node) {
        printf("vfs_creatat: failed to allocate fscache node for new file %s\n", name);
        return -ENOMEM;
    }

    int res = parent->fsops->create_child(parent, name, stat, new_node);

    if (res < 0) {
        _fscache_release_node_readable(new_node);
        return res;
    }

    if (out) {
        *out = new_node;
    } else {
        _fscache_release_node_readable(new_node);
    }

    return res;
}

// This honors the lower 10 (not 12) bits of mode (the rwxrwxrwx bits and the sticky bit).
// Unlike vfs_creatat, this function does NOT honor the setuid and setgid bits, as they have no meaning on directories.
// This ignores anything on stat other than mode and uid/gid
int vfs_mkdirat(vfs_handle_t *at, const char *path, struct kstat stat) {
    if (!path) {
        return -EINVAL;
    }

    if (path[0] == '\0') return -ENOENT;
    if (path[0] != '/' && !at) {
        return -EINVAL;
    }

    fscache_node_t *at_node = vfs_at_get_node(at, path, "vfs_mkdirat");

    fscache_node_t *parent = NULL;
    int res                = fscache_request_node(at_node, path, stat.uid, &parent);
    if (res == FSCACHE_REQUEST_NODE_ONE_LEVEL_AWAY) {
        // We need w and x permissions on the parent
        access_t actual_access = access_check(parent->stat.mode, parent->stat.uid, parent->stat.gid, stat.uid);
        if (!(actual_access & ACCESS_WRITE) || !(actual_access & ACCESS_EXECUTE)) {
            res = -EACCES;
            goto cleanup;
        }

        // Parent exists; create the directory under it
        char *last_slash = NULL;
        const char *p    = path;
        while (*p != '\0') {
            if (*p == '/') {
                last_slash = (char *)p;
            }
            p++;
        }

        last_slash = last_slash ? last_slash + 1 : (char *)path;

        if (!parent->fsops || !parent->fsops->create_child) {
            res = -EROFS;
            goto cleanup;
        }

        fscache_node_t *new_dir_node = fscache_allocate_node();
        if (!new_dir_node) {
            printf("vfs_mkdir: failed to allocate fscache node for new directory %s\n", last_slash);
            res = -ENOMEM;
            goto cleanup;
        }

        stat.mode  = stat.mode & ~022 & (0777 | S_ISVTX); // TODO: apply actual umask from process
        stat.mode |= S_IFDIR;

        res = parent->fsops->create_child(parent, last_slash, stat, new_dir_node);
        _fscache_release_node_readable(new_dir_node);
        goto cleanup;
    } else if (res == 0) {
        // Directory already exists
        res = -EEXIST;
        goto cleanup;
    } else {
        // Some other error
        goto cleanup;
    }

cleanup:
    if (parent) {
        _fscache_release_node_readable(parent);
    }
    return res;
}