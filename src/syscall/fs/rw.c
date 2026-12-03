#include "lib/stdio.h"
#include "memory/kmalloc.h"
#include "plenjos/errno.h"
#include "syscall/fs/syscall_fs.h"
#include "syscall/syscall_helpers.h"
#include "vfs/fscache.h"
#include "vfs/vfs.h"

ssize_t syscall_routine_read(int fd, void *buf, size_t count, task_t *task, mm_t *mm) {
    vfs_handle_t *handle = NULL;

    ssize_t res = (ssize_t)syscall_fs_helper_get_not_dir_handle(fd, task, &handle);
    if (res < 0) {
        return res;
    }

    void *buf_tmp = kmalloc_heap(count);

    if (!buf_tmp) {
        return -ENOMEM;
    }

    // TODO: (SECURITY RISK) check that the final output buffer is valid before reading from the fs at all.
    res = vfs_read(handle, buf_tmp, count);
    // TODO: Sockets, etc. should BLOCK by default

    if (res > 0) {
        int check = copy_to_user_buf(buf, buf_tmp, res, false, mm);
        if (check < 0) {
            kfree_heap(buf_tmp);
            return (ssize_t)check;
        }
    }

    kfree_heap(buf_tmp);
    return res;
}

ssize_t syscall_routine_write(int fd, const void *buf, size_t count, task_t *task) {
    vfs_handle_t *handle = NULL;

    ssize_t res = (ssize_t)syscall_fs_helper_get_not_dir_handle(fd, task, &handle);
    if (res < 0) {
        return res;
    }

    return vfs_write(handle, buf, count);
}

off_t syscall_routine_lseek(int fd, off_t offset, int whence, task_t *task) {
    vfs_handle_t *handle = NULL;

    off_t res = (off_t)syscall_fs_helper_get_handle_and_check_backing_node(fd, task, &handle);
    if (res < 0) {
        return res;
    }

    return vfs_seek(handle, offset, (vfs_seek_whence_t)whence);
}

int syscall_routine_truncate(const char *path, off_t length, task_t *task) {
    vfs_handle_t *handle = NULL;

    char *path_abs = kmalloc_heap(PATH_MAX);
    if (!path_abs) {
        printf("OOM: syscall_routine_truncate: OOM error allocating memory for absolute path buffer\n");
        return -ENOMEM;
    }

    int res = handle_relative_path(path, task, path_abs);
    if (res >= 0) {
        res = vfs_openat(NULL, path_abs, SYSCALL_OPEN_FLAG_WRITE, 0, task->uid, &handle);
    }

    if (res >= 0) {
        res = vfs_truncate(handle, length);
        vfs_close(handle);
    }

    kfree_heap(path_abs);

    return res;
}

int syscall_routine_ftruncate(int fd, off_t length, task_t *task) {
    vfs_handle_t *handle = NULL;

    int res = syscall_fs_helper_get_not_dir_handle(fd, task, &handle);
    if (res < 0) {
        return res;
    }

    return vfs_truncate(handle, length);
}