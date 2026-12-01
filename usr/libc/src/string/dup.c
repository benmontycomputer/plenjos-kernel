#include "errno.h"
#include "stdlib.h"
#include "string.h"

char *strdup(const char *s) {
    size_t size = strlen(s) + 1; // include the NULL terminator

    char *dest = malloc(size);
    if (!dest) {
        errno = ENOMEM;
        return NULL;
    }

    return memcpy(dest, s, size);
}

char *strndup(const char *s, size_t n) {
    // s doesn't need to be terminated if it's at least n bytes long, so don't use strlen()
    size_t len = 0;
    while (len < n && s[len]) len++;

    char *dest = malloc(len + 1);
    if (!dest) {
        errno = ENOMEM;
        return NULL;
    }

    memcpy(dest, s, len);
    dest[len] = '\0';
    return dest;
}