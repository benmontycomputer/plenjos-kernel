#include "syscall/fs/syscall_fs.h"

#include "devices/storage/drive.h"
#include "devices/sysdrivers.h"
#include "lib/string.h"
#include "plenjos/errno.h"
#include "plenjos/fcntl.h"
#include "plenjos/types.h"
#include "stdint.h"

#include <limits.h>

void syscall_handle_fs_call(registers_t *regs, task_t *task, mm_t *mm) {
    uint64_t call = CALL(regs);

    switch (call) {
    case SYSCALL_READ: {
        regs->rax = (uint64_t)syscall_routine_read(ARG1(regs), (void *)ARG2(regs), (size_t)ARG3(regs), task, mm);
        break;
    }
    case SYSCALL_WRITE: {
        if (ARG3(regs) == 0) {
            regs->rax = 0;
            break;
        }
        void *kbuf = kmalloc_heap((size_t)ARG3(regs));
        if (!kbuf) {
            printf("OOM: syscall_handle_fs_call: failed to allocate kernel buffer for write syscall of %p bytes\n",
                   (size_t)ARG3(regs));
            regs->rax = (uint64_t)-ENOMEM;
            break;
        }

        int check = copy_to_kernel_buf(kbuf, (void *)ARG2(regs), (size_t)ARG3(regs), mm);
        if (check < 0) {
            kfree_heap(kbuf);
            regs->rax = (uint64_t)check;
            break;
        }

        regs->rax = (uint64_t)syscall_routine_write(ARG1(regs), (const void *)kbuf, (size_t)ARG3(regs), task);
        kfree_heap(kbuf);
        break;
    }
    case SYSCALL_TRUNCATE: {
        const char *path = NULL;
        regs->rax        = handle_string_arg(ARG1(regs), &path, mm);
        if (path) {
            regs->rax = (uint64_t)syscall_routine_truncate(path, ARG2(regs), task);
            kfree_heap(path);
        }
        break;
    }
    case SYSCALL_FTRUNCATE: {
        regs->rax = (uint64_t)syscall_routine_ftruncate((int)ARG1(regs), ARG2(regs), task);
        break;
    }
    case SYSCALL_OPEN: {
        const char *path = NULL;
        regs->rax        = handle_string_arg(ARG1(regs), &path, mm);
        if (path) {
            regs->rax
                = (uint64_t)syscall_routine_open(path, (syscall_open_flags_t)ARG2(regs), (mode_t)ARG3(regs), task);
            kfree_heap(path);
        }
        break;
    }
    case SYSCALL_DUP2: {
        if (ARG1(regs) > INT_MAX || ARG2(regs) > INT_MAX) {
            regs->rax = (uint64_t)-EBADF;
            break;
        }
        regs->rax = (uint64_t)task_handles_dup2(task->handles, (int)ARG1(regs), (int)ARG2(regs));
        break;
    }
    case SYSCALL_CLOSE: {
        if (ARG1(regs) > INT_MAX) {
            regs->rax = (uint64_t)-EBADF;
            break;
        }
        regs->rax = (uint64_t)task_handles_free_fd(task->handles, ARG1(regs));
        break;
    }
    case SYSCALL_FSTATAT: {
        // int dirfd, const char *restrict pathname, struct stat *restrict buf, int flags
        if (ARG4(regs) & AT_USE_DIRFD_NO_PATH) {
            regs->rax = (uint64_t)syscall_routine_fstatat(ARG1(regs), NULL, ARG3(regs), ARG4(regs), task, mm);
            break;
        }
        const char *path = NULL;
        regs->rax        = handle_string_arg(ARG2(regs), &path, mm);
        if (path) {
            regs->rax = (uint64_t)syscall_routine_fstatat(ARG1(regs), path, ARG3(regs), ARG4(regs), task, mm);
            kfree_heap(path);
        }
        break;
    }
    case SYSCALL_FACCESSAT: {
        // int dirfd, const char *pathname, int mode, int flags
        if (ARG4(regs) & AT_USE_DIRFD_NO_PATH) {
            regs->rax = (uint64_t)syscall_routine_faccessat(ARG1(regs), NULL, ARG3(regs), ARG4(regs), task);
            break;
        }
        const char *path = NULL;
        regs->rax        = handle_string_arg(ARG2(regs), &path, mm);
        if (path) {
            regs->rax = (uint64_t)syscall_routine_faccessat(ARG1(regs), path, ARG3(regs), ARG4(regs), task);
            kfree_heap(path);
        }
        break;
    }
    // case SYSCALL_POLL:
    case SYSCALL_LSEEK: {
        regs->rax = (uint64_t)syscall_routine_lseek(ARG1(regs), (ssize_t)ARG2(regs), (int)ARG3(regs), task);
        break;
    }
    case SYSCALL_GETDENTS: {
        regs->rax = (uint64_t)syscall_routine_getdents(ARG1(regs), (void *)ARG2(regs), (size_t)ARG3(regs), task, mm);
        break;
    }
    case SYSCALL_MKDIR: {
        const char *path = NULL;
        regs->rax        = handle_string_arg(ARG1(regs), &path, mm);
        if (path) {
            regs->rax = (uint64_t)syscall_routine_mkdir(path, (mode_t)ARG2(regs), task);
            kfree_heap(path);
        }
        break;
    }
    /* case SYSCALL_RMDIR:
    case SYSCALL_RENAME:
    case SYSCALL_CHMOD:
    case SYSCALL_FCHMOD:
    case SYSCALL_CHOWN:
    case SYSCALL_FCHOWN:
    case SYSCALL_LCHOWN: */
    // TODO: modify file groups
    case SYSCALL_GETCWD: {
        regs->rax = (uint64_t)syscall_routine_getcwd(ARG1(regs), (size_t)ARG2(regs), task, mm);
        break;
    }
    case SYSCALL_CHDIR: {
        const char *path = NULL;
        regs->rax        = handle_string_arg(ARG1(regs), &path, mm);
        if (path) {
            regs->rax = (uint64_t)syscall_routine_chdir(path, task);
            kfree_heap(path);
        }
        break;
    }
    case SYSCALL_MOUNT: {
        if (task->uid != 0) {
            regs->rax = -EACCES;
            break;
        }

        const char *dev    = NULL;
        const char *target = NULL;
        regs->rax          = handle_string_arg(ARG1(regs), &dev, mm);
        if (dev) {
            regs->rax = handle_string_arg(ARG2(regs), &target, mm);
            if (target) {
                vfs_handle_t *dev_handle = NULL;
                char *dev_path           = kmalloc_heap(PATH_MAX);
                char *target_path        = kmalloc_heap(PATH_MAX);

                if (dev_path && target_path) {
                    regs->rax = (uint64_t)handle_relative_path(dev, task, dev_path);
                    if (!regs->rax) {
                        regs->rax = (uint64_t)handle_relative_path(target, task, target_path);
                    }
                    if (!regs->rax) {
                        regs->rax = vfs_openat(NULL, dev_path, SYSCALL_OPEN_FLAG_READ, 0, task->uid, &dev_handle);

                        if (!regs->rax) {
                            regs->rax = drive_mount_from_handle(dev_handle, target_path);
                            vfs_close(dev_handle);
                        }
                    }
                }

                if (dev_path) {
                    kfree_heap(dev_path);
                }

                if (target_path) {
                    kfree_heap(target_path);
                }

                kfree_heap(target);
            }
            kfree_heap(dev);
        }
        break;
    }
    /* case SYSCALL_FCHDIR:
    case SYSCALL_LINK:
    case SYSCALL_UNLINK:
    case SYSCALL_SYMLINK:
    case SYSCALL_READLINK: */
    default: {
        printf("syscall_handle_fs_call: unrecognized filesystem syscall %p\n", call);
        regs->rax = (uint64_t)-ENOSYS;
        break;
    }
    }
}