#include "string.h"

#include <stdint.h>

/* Copying functions */
// Allows 8-byte accesses to memory of any type and alignment
typedef uint64_t __attribute__((may_alias, aligned(1))) unaligned_u64;

void *memcpy(void *dest, const void *src, size_t n) {
    void *d       = dest;
    size_t qwords = n / 8;
    size_t bytes  = n % 8;

    asm volatile("rep movsq" : "+D"(d), "+S"(src), "+c"(qwords) : : "memory");
    asm volatile("rep movsb" : "+D"(d), "+S"(src), "+c"(bytes) : : "memory");

    return dest;
}

void *memset(void *s, int c, size_t n) {
    void *d          = s;
    uint64_t pattern = (uint8_t)c * 0x0101010101010101ULL; // c in every byte
    size_t qwords    = n / 8;
    size_t bytes     = n % 8;

    asm volatile("rep stosq" : "+D"(d), "+c"(qwords) : "a"(pattern) : "memory");
    asm volatile("rep stosb" : "+D"(d), "+c"(bytes) : "a"(pattern) : "memory");

    return s;
}

void *memmove(void *dest, const void *src, size_t n) {
    // Copying forwards is safe unless dest starts inside the source buffer (the subtraction wraps if dest < src)
    if ((uintptr_t)dest - (uintptr_t)src >= n) {
        return memcpy(dest, src, n);
    }

    // Copy backwards
    uint8_t *d       = dest;
    const uint8_t *s = src;
    while (n >= 8) {
        n                         -= 8;
        *(unaligned_u64 *)(d + n)  = *(const unaligned_u64 *)(s + n);
    }
    while (n) {
        n--;
        d[n] = s[n];
    }

    return dest;
}

char *strcpy(char *dest, const char *src) {
    size_t len = strlen(src) + 1;
    memcpy(dest, src, len);
    return dest;
}

char *strncpy(char *dest, const char *src, size_t n) {
    if (n == 0) return dest;

    size_t len = strlen(src);

    if (len >= n) {
        memcpy(dest, src, n);
    } else {
        memcpy(dest, src, len);
        while (len < n) {
            dest[len] = 0;
            len++;
        }
    }

    return dest;
}