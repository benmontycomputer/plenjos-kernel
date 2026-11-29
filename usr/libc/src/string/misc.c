#include "string.h"

#include <stdint.h>

/* Miscellaneous functions */

void *memset(void *s, int c, size_t n) {
    uint8_t *p = (uint8_t *)s;

    for (size_t i = 0; i < n; i++) {
        p[i] = (uint8_t)c;
    }

    return s;
}

#include "errno.h"

char *strerror(int errnum) {
    static const char *const messages[] = {
        [0]            = "Success",
        [ENOENT]       = "No such file or directory",
        [EIO]          = "Input/output error",
        [ENOEXEC]      = "Exec format error",
        [EBADF]        = "Bad file descriptor",
        [ENOMEM]       = "Cannot allocate memory",
        [EACCES]       = "Permission denied",
        [EFAULT]       = "Bad address",
        [EEXIST]       = "File exists",
        [ENOTDIR]      = "Not a directory",
        [EISDIR]       = "Is a directory",
        [EINVAL]       = "Invalid argument",
        [EMFILE]       = "Too many open files",
        [ENOSPC]       = "No space left on device",
        [ESPIPE]       = "Illegal seek",
        [EDOM]         = "Numerical argument out of domain",
        [ERANGE]       = "Result too large",
        [ENAMETOOLONG] = "File name too long",
        [ENOSYS]       = "Function not implemented",
        [ENOTEMPTY]    = "Directory not empty",
    };
    const int count = sizeof(messages) / sizeof(messages[0]);

    if (errnum < 0 || errnum >= count || !messages[errnum]) {
        return "Unknown error";
    }

    return (char *)messages[errnum];
}

// TODO: theoretically, this can be sped up using SIMD instructions
size_t strlen(const char *s) {
    const char *adj = s;

    while (*adj) {
        ++adj;
    }

    return (size_t)(adj - s);
}