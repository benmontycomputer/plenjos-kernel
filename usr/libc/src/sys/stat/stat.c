#include "sys/stat.h"

#include "sys/syscall.h"
#include "errno.h"

int fstat(int fd, struct stat *buf) {
    return fstatat(fd, NULL, buf, AT_USE_DIRFD_NO_PATH);
}

int fstatat(int dirfd, const char *restrict pathname, struct stat *restrict buf, int flags) {
    int res = syscall_fstatat(dirfd, pathname, buf, flags);
    if (res < 0) {
        errno = -res;
        return -1;
    }
    return 0;
}

int lstat(const char *restrict path, struct stat *restrict buf) {
    return fstatat(AT_FDCWD, path, buf, AT_SYMLINK_NOFOLLOW);
}

int stat(const char *restrict path, struct stat *restrict buf) {
    return fstatat(AT_FDCWD, path, buf, 0);
}