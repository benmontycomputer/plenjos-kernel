#include "../stdio/stdio_internal.h"
#include "errno.h"
#include "plenjos/dev/fb.h"
#include "stdio.h"
#include "stdlib.h"
#include "stdlib_internal.h"
#include "string.h"
#include "sys/syscall.h"
#include "unistd.h"

FILE _stdin = {
    .fd    = 0,
    .flags = __FILE_STATIC,
};

FILE _stdout = {
    .fd    = 1,
    .flags = __FILE_STATIC,
};

FILE _stderr = {
    .fd    = 2,
    .flags = __FILE_STATIC,
};

int errno = 0;

__attribute__((aligned(0x1000))) //
fb_info_t fb_info;

char **environ;
static int _argc;
static char **_argv;

void initialize_standard_library(int argc, char *argv[], int envc, char *envp[]) {
    stdin  = &_stdin;
    stdout = &_stdout;
    stderr = &_stderr;

    _stdin.ops  = &__file_ops;
    _stdout.ops = &__file_ops;
    _stderr.ops = &__file_ops;

    // argv[] is NULL-terminated with envp directly after it; ignore the envp param
    (void)envc;
    (void)envp;
    _argc   = argc;
    _argv   = argv;
    environ = &argv[argc + 1];

    syscall_get_fb(&fb_info);
    init_heap();

    // printf("initialize_standard_library called (argc=%d, argv=%p, envc=%d, envp=%p) \n", argc, argv, envc, envp);
}

#define ATEXIT_MAX 32

static void (*atexit_funcs[ATEXIT_MAX])(void);
static int atexit_count;

int atexit(void (*func)(void)) {
    if (atexit_count >= ATEXIT_MAX) {
        return -1;
    }

    atexit_funcs[atexit_count++] = func;
    return 0;
}

_Noreturn void exit(int status) {
    while (atexit_count != 0) {
        atexit_funcs[--atexit_count]();
    }

    // TODO: once FILE is buffered, flush stdio buffers here
    // TODO: pass exit status code
    // TODO: exit group
    _exit(status);
}

_Noreturn void _Exit(int status) {
    _exit(status);
}

char *getenv(const char *name) {
    if (!name || !*name || strchr(name, '=')) {
        return NULL;
    }

    size_t n = strlen(name);
    for (char **e = environ; e && *e; e++) {
        if (strncmp(*e, name, n) == 0 && (*e)[n] == '=') {
            return *e + n + 1;
        }
    }

    return NULL;
}

// Initial environ is on the stack, so this holds the one we last alloc'd for realloc()
static char **allocated_environ;
int setenv(const char *name, const char *value, int overwrite) {
    if (!name || !*name || strchr(name, '=')) {
        errno = EINVAL;
        return -1;
    }

    size_t n   = strlen(name);
    size_t len = n + strlen(value) + 2;
    char *new  = malloc(len);
    if (!new) {
        errno = ENOMEM;
        return -1;
    }
    snprintf(new, len, "%s=%s", name, value);

    char **e = environ;
    for (; e && *e; e++) {
        if (strncmp(*e, name, n) == 0 && (*e)[n] == '=') {
            if (overwrite) {
                *e = new;
            } else {
                free(new);
            }
            return 0;
        }
    }

    size_t count = e ? (size_t)(e - environ) : 0;
    char **res;
    if (environ && environ == allocated_environ) {
        res = realloc(environ, sizeof(char *) * (count + 2));
    } else {
        res = malloc(sizeof(char *) * (count + 2));
        if (res && count) memcpy(res, environ, sizeof(char *) * count);
    }
    if (!res) {
        free(new);
        errno = ENOMEM;
        return -1;
    }
    res[count]     = new;
    res[count + 1] = NULL;
    environ = allocated_environ = res;
    return 0;
}