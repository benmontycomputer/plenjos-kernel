#include "string.h"

#include <stdint.h>

// Allows 8-byte accesses to memory of any type and alignment
typedef uint64_t __attribute__((may_alias, aligned(1))) unaligned_u64;

/* Comparison functions */

int memcmp(const void *s1, const void *s2, size_t n) {
    const uint8_t *p1 = s1;
    const uint8_t *p2 = s2;

    // Skip over equal data 8 bytes at a time
    while (n >= 8 && *(const unaligned_u64 *)p1 == *(const unaligned_u64 *)p2) {
        p1 += 8;
        p2 += 8;
        n -= 8;
    }

    // Find the first differing byte, if there is one
    for (; n; p1++, p2++, n--) {
        if (*p1 != *p2) {
            return *p1 < *p2 ? -1 : 1;
        }
    }

    return 0;
}

int strcmp(const char *s1, const char *s2) {
    while (*s1 && (*s1 == *s2)) {
        ++s1;
        ++s2;
    }
    return (*(unsigned char *)s1 - *(unsigned char *)s2);
}

int strcoll(const char *s1, const char *s2);

int strncmp(const char *s1, const char *s2, size_t n) {
    while (n && *s1 && (*s1 == *s2)) {
        ++s1;
        ++s2;
        --n;
    }
    if (n == 0) {
        return 0;
    } else {
        return (*(unsigned char *)s1 - *(unsigned char *)s2);
    }
}

size_t strxfrm(char *dest, const char *src, size_t n);