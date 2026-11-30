#include "sys/stat.h"

#include "sys/syscall.h"
#include "errno.h"

int fstat(int fd, struct stat *buf) {
    int res = syscall_fstat(fd, buf);
    if (res < 0) {
        errno = -res;
        return -1;
    }
    return 0;
}

int fstatat(int dirfd, const char *restrict pathname, struct stat *restrict buf, int flags);

int lstat(const char *restrict path, struct stat *restrict buf) {
    int res = syscall_lstat(path, buf);
    if (res < 0) {
        errno = -res;
        return -1;
    }
    return 0;
}

int stat(const char *restrict path, struct stat *restrict buf) {
    int res = syscall_stat(path, buf);
    if (res < 0) {
        errno = -res;
        return -1;
    }
    return 0;
}