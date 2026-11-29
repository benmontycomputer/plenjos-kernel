#include "errno.h"
#include "stdlib.h"
#include "string.h"

char *strdup(const char *s) {
    size_t size = strlen(s);

    char *dest = malloc(size);
    if (!dest) {
        errno = ENOMEM;
        return NULL;
    }

    return memcpy(dest, s, size);
}

char *strndup(const char *s, size_t n) {
    size_t size = strlen(s);
    if (size > n) size = n;

    char *dest = malloc(size);
    if (!dest) {
        errno = ENOMEM;
        return NULL;
    }

    dest[size - 1] = '\0';
    return memcpy(dest, s, size - 1);
}