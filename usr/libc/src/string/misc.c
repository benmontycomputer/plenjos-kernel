#include "string.h"

#include <stdint.h>

// Allows 8-byte accesses to memory of any type and alignment
typedef uint64_t __attribute__((may_alias, aligned(1))) unaligned_u64;

/* Miscellaneous functions */

void *memset(void *s, int c, size_t n) {
    void *d          = s;
    uint64_t pattern = (uint8_t)c * 0x0101010101010101ULL; // c in every byte
    size_t qwords    = n / 8;
    size_t bytes     = n % 8;

    asm volatile("rep stosq" : "+D"(d), "+c"(qwords) : "a"(pattern) : "memory");
    asm volatile("rep stosb" : "+D"(d), "+c"(bytes) : "a"(pattern) : "memory");

    return s;
}

#include "errno.h"

char *strerror(int errnum) {
    static const char *const messages[] = {
        [0]            = "Success",
        [ENOENT]       = "No such file or directory",
        [EIO]          = "Input/output error",
        [E2BIG]        = "Argument list too long",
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
        [EFBIG]        = "File too large",
        [ENOSPC]       = "No space left on device",
        [ESPIPE]       = "Illegal seek",
        [EROFS]        = "Read-only filesystem",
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