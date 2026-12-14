#pragma once

// TODO: implement locks or something to keep track of what files are opened by who

#include "lib/mode.h"
#include "plenjos/dirent.h"
#include "plenjos/stat.h"
#include "plenjos/syscall.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct fscache_node fscache_node_t;
typedef struct vfs_handle vfs_handle_t;
typedef struct vfs_ops_block vfs_ops_block_t;

typedef enum vfs_seek_whence {
    VFS_SEEK_SET = 0,
    VFS_SEEK_CUR = 1,
    VFS_SEEK_END = 2,
} vfs_seek_whence_t;

// TODO: across various functions, there is reused code that finds the last component of a path. Make this a helper
// function.

// NOTE: len > SSIZE_MAX is UNDEFINED BEHAVIOR and should never be called for the raw read and write funcs. vfs_read()
// and vfs_write() do handle this.

// NOTE: these functions do NOT need to check for handle->backing_node; vfs_* must check that in order to find these
// functions in the first place.

// User-invocable functions:

// The read function reads from almost all file types, but it doubles as getdents for directories
typedef ssize_t (*vfs_read_func_t)(vfs_handle_t *handle, void *buf, size_t len);

// TODO: should this have an option to skip flush?
// The write function writes to a file
typedef ssize_t (*vfs_write_func_t)(vfs_handle_t *handle, const void *buf, size_t len);

typedef int (*vfs_truncate_func_t)(vfs_handle_t *handle, off_t len);

// The seek function changes the current position in the file or directory
typedef off_t (*vfs_seek_func_t)(vfs_handle_t *handle, off_t offset, vfs_seek_whence_t whence);

// The close function closes the file handle
typedef int (*vfs_close_func_t)(vfs_handle_t *handle);

// fscache functions:

// Create child; this can be used to create files or directories (but NOT links). The resulting node is read-locked
// unless NULL is passed for out. If a node is passed in, the newly created child is loaded into the fscache (the node
// MUST be allocated already). Otherwise, the new child isn't loaded.
typedef int (*vfs_create_child_func_t)(fscache_node_t *parent, const char *name, struct kstat stat,
                                       fscache_node_t *node);

// The load function loads a child from a parent (directory)
typedef int (*vfs_load_func_t)(fscache_node_t *node, const char *name, fscache_node_t *out);

// The unload function takes care of cleaning up any internal data associated with a node before it is evicted
typedef int (*vfs_unload_func_t)(fscache_node_t *node);

// Mounts a filesystem at the given mount point node. The mount point node is guaranteed to be a directory.
typedef bool (*vfs_mount_func_t)(const char *device, fscache_node_t *mount_point);

// The stat function; doesn't require any permissions on the node, but all parent directories must be executable to
// reach it This may be needed again if we implement any filesystems where stat can be changed without the knowledge of
// the fscache_node_t typedef ssize_t (*vfs_stat_func_t)(fscache_node_t *node, struct kstat *out_stat);

typedef unsigned char vfs_handle_flags_t;

// These flags must be handled by the backing driver
#define VFS_NONBLOCK 0x01 // Don't wait for e.g. keypress, etc.
#define VFS_APPEND   0x02 // Seek to end on write

// The access remains unchanged throughout the lifetime of the handle; it is only checked on file open.
struct vfs_handle {
    access_t access;
    vfs_handle_flags_t flags; // Handled by the backing driver
    fscache_node_t *backing_node;

    atomic_int ref_cnt;

    // This is filesystem-specific
    uint64_t instance_data[4];
};

// NOTE: filesystem drivers are responsible for updating the backing node's stat field if an operation would change it.
struct vfs_ops_block {
    char *fsname;

    vfs_read_func_t read;
    vfs_write_func_t write;
    vfs_truncate_func_t truncate;
    vfs_seek_func_t seek;
    vfs_close_func_t close;

    // fscache functions
    vfs_create_child_func_t create_child;
    vfs_load_func_t load_node;
    vfs_unload_func_t unload_node;
};

typedef struct vfs_filesystem {
    const char *name;
    vfs_mount_func_t mount;

    uint64_t instance_data[4];
} vfs_filesystem_t;

void vfs_init(void);

int vfs_handle_ref(vfs_handle_t *handle);

int vfs_close(vfs_handle_t *f);

ssize_t vfs_read(vfs_handle_t *f, void *buf, size_t len);
ssize_t vfs_write(vfs_handle_t *f, const void *buf, size_t len);
int vfs_truncate(vfs_handle_t *f, off_t length);

// Whether a node can't be modified because its filesystem doesn't support it. The node must be locked or referenced.
bool vfs_node_is_read_only(const fscache_node_t *node);

off_t vfs_seek(vfs_handle_t *f, off_t offset, vfs_seek_whence_t whence);

/**
 * If we create, only the lower 12 bits of mode_if_create (3 special bits + rwxrwxrwx) are honored.
 * The special bits are setuid, setgid, and sticky.
 * This function can't create directories; that must be done through a separate function.
 * If out is NULL, we just check for existence and permissions.
 *
 * Permissions are ONLY checked upon file opening; the handle's permissions don't change throughout its lifetime.
 * If this function creates a file, the resulting handle has whatever permissions are requested in flags (READ, WRITE,
 * EX), NOT LIMITED BY mode_if_create. mode_if_create is also masked by the process's umask before being applied.
 */
// TODO: check process's umask instead of just assuming 022
int vfs_openat(vfs_handle_t *at, const char *path, syscall_open_flags_t flags, mode_t mode_if_create, uid_t uid,
               vfs_handle_t **out);
int vfs_mkdirat(vfs_handle_t *at, const char *path, struct kstat stat);

int vfs_helper_create_handle(fscache_node_t *node, access_t access, vfs_handle_flags_t flags, vfs_handle_t **out);