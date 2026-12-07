#include "lib/stdio.h"
#include "lib/string.h"
#include "plenjos/errno.h"
#include "syscall/fs/syscall_fs.h"
#include "vfs/vfs.h"

int syscall_routine_open(const char *restrict path, syscall_open_flags_t flags, mode_t mode, task_t *task) {
    int res = 0;

    char *path_abs = kmalloc_heap(PATH_MAX);
    if (!path_abs) {
        printf("OOM Error: syscall_routine_open: OOM error allocating memory for absolute path buffer\n");
        return -ENOMEM;
    }

    res = handle_relative_path(path, task, path_abs);
    if (res < 0) {
        kfree_heap(path_abs);
        return res;
    }

    vfs_handle_t *handle = NULL;

    res = vfs_openat(NULL, path_abs, flags, mode, task->uid, &handle);
    if (res < 0) {
        kfree_heap(path_abs);
        return res;
    }

    kfree_heap(path_abs);

    int fd = task_handles_alloc_fd(task->handles, handle);
    if (fd == -1) {
        vfs_close(handle);
        return -EMFILE;
    }

    return fd;
}

int syscall_routine_close(int fd, task_t *task) {
    vfs_handle_t *handle = task_handles_get_fd(task->handles, fd);
    if (!handle) {
        return -EINVAL;
    }

    task_handles_free_fd(task->handles, fd);

    vfs_close(handle);
    return 0;
}