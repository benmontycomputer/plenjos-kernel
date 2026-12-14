#include "errno.h"
#include "sys/syscall.h"
#include "unistd.h"

ssize_t read(int fd, void *buf, size_t count) {
    ssize_t res = syscall_read(fd, buf, count);

    if (res < 0) {
        errno = (int)-res;
        return -1;
    }

    return res;
}

ssize_t write(int fd, const void *buf, size_t count) {
    ssize_t res = syscall_write(fd, buf, count);

    if (res < 0) {
        errno = (int)-res;
        return -1;
    }

    return res;
}

int close(int fd) {
    int res = syscall_close(fd);

    if (res < 0) {
        errno = -res;
        return -1;
    }

    return 0;
}

off_t lseek(int fd, off_t offset, int whence) {
    off_t res = syscall_lseek(fd, offset, whence);

    if (res < 0) {
        errno = (int)-res;
        return -1;
    }

    return res;
}

int faccessat(int dirfd, const char *pathname, int mode, int flags) {
    int res = syscall_faccessat(dirfd, pathname, mode, flags);

    if (res < 0) {
        errno = -res;
        return -1;
    }

    return 0;
}

int access(const char *pathname, int mode) {
    return faccessat(AT_FDCWD, pathname, mode, 0);
}

int dup2(int oldfd, int newfd) {
    return syscall_dup2(oldfd, newfd);
}