#include "plenjos/stat.h"

#include "lib/stdio.h"
#include "plenjos/errno.h"
#include "plenjos/fcntl.h"
#include "plenjos/syscall.h"
#include "syscall/fs/syscall_fs.h"
#include "syscall/syscall_helpers.h"
#include "vfs/fscache.h"
#include "vfs/vfs.h"

// Handle must be valid and have a backing node
static int syscall_routine_stat_from_handle(vfs_handle_t *handle, uint64_t out_stat_ptr, mm_t *mm) {
    int res = 0;

    fscache_node_t *node = handle->backing_node;

    struct stat converted;
    memset(&converted, 0, sizeof(converted)); /* stop information leak from padding bytes that compiler may not clear */
    struct kstat internal = node->stat;

    converted.st_dev  = internal.dev;
    converted.st_mode = internal.mode;
    converted.st_uid  = internal.uid;
    converted.st_gid  = internal.gid;
    converted.st_rdev = internal.rdev;
    converted.st_size = internal.size;

    res = copy_to_user_buf((void *)out_stat_ptr, &converted, sizeof(converted), false, mm);
    if (res < 0) {
        return res;
    }

    return res;
}

static int syscall_routine_stat(const char *restrict path, uint64_t out_stat_ptr, task_t *task, mm_t *mm) {
    int res = 0;

    char *path_abs = kmalloc_heap(PATH_MAX);
    if (!path_abs) {
        printf("OOM Error: syscall_routine_stat: OOM error allocating memory for absolute path buffer\n");
        return -ENOMEM;
    }

    vfs_handle_t *handle = NULL;

    res = handle_relative_path(path, task, path_abs);
    if (res < 0) {
        printf("syscall_routine_stat: failed to handle relative path %s for task %s (tid %p), errno %d\n", path,
               task->name, task->tid, res);
        goto cleanup;
    }

    // No permissions needed on the file itself; we just need to be able to reach it.
    res = vfs_openat(NULL, path_abs, 0, 0, task->uid, &handle);
    if (res < 0) {
        printf("syscall_routine_stat: vfs_open failed for path %s for task %s (tid %p), errno %d\n", path_abs,
               task->name, task->tid, res);
        goto cleanup;
    }

    if (!handle || handle->backing_node == NULL) {
        printf("syscall_routine_stat: vfs_handle is NULL or has no backing node for path %s for task %s (tid %p)\n",
               path_abs, task->name, task->tid);
        res = -EIO;
        goto cleanup;
    }

    res = syscall_routine_stat_from_handle(handle, out_stat_ptr, mm);

cleanup:
    kfree_heap(path_abs);
    if (handle) vfs_close(handle);
    return res;
}

static int syscall_routine_fstat(int fd, uint64_t out_stat_ptr, task_t *task, mm_t *mm) {
    vfs_handle_t *handle = NULL;

    int res = syscall_fs_helper_get_handle_and_check_backing_node(fd, task, &handle);
    if (res < 0) {
        printf("syscall_routine_fstat: failed to get handle with backing node\n");
        return res;
    }

    return syscall_routine_stat_from_handle(handle, out_stat_ptr, mm);
}

// int dirfd, const char *restrict pathname, struct stat *restrict buf, int flags
int syscall_routine_fstatat(int dirfd, const char *restrict pathname, uint64_t out_stat_ptr, int flags, task_t *task,
                            mm_t *mm) {
    if (flags & ~(AT_SYMLINK_NOFOLLOW | AT_USE_DIRFD_NO_PATH)) {
        return -EINVAL;
    }

    if (flags & AT_USE_DIRFD_NO_PATH) {
        return syscall_routine_fstat(dirfd, out_stat_ptr, task, mm);
    }

    // TODO: if flags & AT_SYMLINK_NOFOLLOW, don't follow last symbolic link
    if (pathname[0] == '/' || dirfd == AT_FDCWD) {
        return syscall_routine_stat(pathname, out_stat_ptr, task, mm);
    }

    if (pathname[0] == '\0') return -ENOENT;

    vfs_handle_t *dir = NULL;
    int res           = syscall_fs_helper_get_dir_handle(dirfd, task, &dir);
    if (res < 0) {
        return res;
    }

    vfs_handle_t *handle = NULL;
    res                  = vfs_openat(dir, pathname, 0, 0, task->uid, &handle);
    if (res < 0) {
        return res;
    }

    res = syscall_routine_stat_from_handle(handle, out_stat_ptr, mm);
    vfs_close(handle);
    return res;
}