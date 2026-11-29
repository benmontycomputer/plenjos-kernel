#include "fcntl.h"

#include "errno.h"
#include "stdio.h"
#include "sys/syscall.h"

int open(const char *pathname, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }

    syscall_open_flags_t kernel_flags = 0;

    int accmode = flags & O_ACCMODE;
    switch (accmode) {
    case O_RDONLY:
        kernel_flags = SYSCALL_OPEN_FLAG_READ;
        break;
    case O_WRONLY:
        kernel_flags = SYSCALL_OPEN_FLAG_WRITE;
        break;
    case O_RDWR:
        kernel_flags = SYSCALL_OPEN_FLAG_READ | SYSCALL_OPEN_FLAG_WRITE;
        break;
    case O_EXEC:
        kernel_flags = SYSCALL_OPEN_FLAG_EX;
        break;
    case O_SEARCH:
        kernel_flags = SYSCALL_OPEN_FLAG_EX | SYSCALL_OPEN_FLAG_DIRECTORY;
        break;
    }

    /* All other flags are directly equivalent to their kernel flag */
    kernel_flags |= flags & ~O_ACCMODE;

    int res = syscall_open(pathname, kernel_flags, mode);
    if (res < 0) {
        errno = -res;
        return -1;
    }

    return res;
}