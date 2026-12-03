#include "lib/mode.h"
#include "lib/stdio.h"
#include "plenjos/errno.h"
#include "plenjos/fcntl.h"
#include "plenjos/syscall.h"
#include "plenjos/unistd.h"
#include "syscall/fs/syscall_fs.h"
#include "syscall/syscall_helpers.h"
#include "vfs/fscache.h"
#include "vfs/vfs.h"

// Checks the file behind an already open fd. mode must be valid.
static int syscall_routine_faccess(int fd, int mode, task_t *task) {
    vfs_handle_t *handle = NULL;

    int res = syscall_fs_helper_get_handle_and_check_backing_node(fd, task, &handle);
    if (res < 0) {
        return res;
    }

    access_t wanted = 0;
    if (mode & R_OK) wanted |= ACCESS_READ;
    if (mode & W_OK) wanted |= ACCESS_WRITE;
    if (mode & X_OK) wanted |= ACCESS_EXECUTE;

    if ((mode & W_OK) && vfs_node_is_read_only(handle->backing_node)) {
        return -EROFS;
    }

    struct kstat stat = handle->backing_node->stat;
    access_t granted  = access_check(stat.mode, stat.uid, stat.gid, task->uid);

    return (granted & wanted) == wanted ? 0 : -EACCES;
}

// Checks the file at a path, which must be absolute if at is NULL. mode must be valid.
static int syscall_routine_access_path(vfs_handle_t *at, const char *path, int mode, task_t *task) {
    syscall_open_flags_t flags = 0;
    if (mode & R_OK) flags |= SYSCALL_OPEN_FLAG_READ;
    if (mode & W_OK) flags |= SYSCALL_OPEN_FLAG_WRITE;
    if (mode & X_OK) flags |= SYSCALL_OPEN_FLAG_EX;

    // Without an out handle, vfs_openat() only checks that the file exists and that we have these permissions
    return vfs_openat(at, path, flags, 0, task->uid, NULL);
}

// Like syscall_routine_access_path, but relative paths are relative to the cwd
static int syscall_routine_access(const char *restrict path, int mode, task_t *task) {
    char *path_abs = kmalloc_heap(PATH_MAX);
    if (!path_abs) {
        printf("OOM Error: syscall_routine_access: OOM error allocating memory for absolute path buffer\n");
        return -ENOMEM;
    }

    int res = handle_relative_path(path, task, path_abs);
    if (res >= 0) {
        res = syscall_routine_access_path(NULL, path_abs, mode, task);
    }

    kfree_heap(path_abs);
    return res;
}

// int dirfd, const char *pathname, int mode, int flags
int syscall_routine_faccessat(int dirfd, const char *restrict pathname, int mode, int flags, task_t *task) {
    if (mode & ~(R_OK | W_OK | X_OK)) {
        return -EINVAL;
    }

    // AT_EACCESS needs no handling yet, as tasks don't have separate effective IDs
    if (flags & ~(AT_EACCESS | AT_SYMLINK_NOFOLLOW | AT_USE_DIRFD_NO_PATH)) {
        return -EINVAL;
    }

    if (flags & AT_USE_DIRFD_NO_PATH) {
        return syscall_routine_faccess(dirfd, mode, task);
    }

    // TODO: if flags & AT_SYMLINK_NOFOLLOW, don't follow last symbolic link
    if (pathname[0] == '/' || dirfd == AT_FDCWD) {
        return syscall_routine_access(pathname, mode, task);
    }

    if (pathname[0] == '\0') return -ENOENT;

    vfs_handle_t *dir = NULL;
    int res           = syscall_fs_helper_get_dir_handle(dirfd, task, &dir);
    if (res < 0) {
        return res;
    }

    return syscall_routine_access_path(dir, pathname, mode, task);
}
