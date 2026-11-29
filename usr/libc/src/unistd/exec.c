#include "errno.h"
#include "stdlib.h"
#include "string.h"
#include "sys/syscall.h"
#include "unistd.h"

extern char **environ;

// NOTE: colons cannot be escaped in PATH; they are always splitters

static const char *PATH_DEFAULT = "/bin:/usr/bin";

int execve(const char *path, char *const argv[], char *const envp[]) {
    size_t argc = 0, envc = 0;
    while (argv && argv[argc]) argc++;
    while (envp && envp[envc]) envc++;

    errno = -syscall_exec(path, argv, envp, argc, envc);
    return -1;
}

// Takes an absolute path; keeps current env
int execv(const char *path, char *const argv[]) {
    return execve(path, argv, environ);
}

// Searches PATH for the file; keeps current env
int execvp(const char *file, char *const argv[]) {
    if (!file) {
        errno = EINVAL;
        return -1;
    }
    if (!*file) {
        errno = -ENOENT;
        return -1;
    }

    if (strchr(file, '/')) {
        // Absolute or relative path; don't search PATH
        return execv(file, argv);
    }

    size_t file_len = strlen(file);
    if (file_len > PATH_MAX) {
        errno = ENAMETOOLONG;
        return -1;
    }

    const char *path = getenv("PATH");
    if (!path) {
        path = PATH_DEFAULT;
    }

    char buf[PATH_MAX];

    int res = ENOENT;

    while (true) {
        const char *end = strchr(path, ':');
        size_t dir_len  = end ? (size_t)(end - path) : strlen(path);

        if (dir_len + file_len + 2 <= PATH_MAX) {
            // Enough room for prefix, '/', file, and '\0'
            size_t i = 0;
            if (dir_len) {
                // Empty entry means current directory
                memcpy(buf, path, dir_len);
                i        = dir_len;
                buf[i++] = '/';
            }
            memcpy(buf + i, file, file_len + 1); // file_len + 1 takes care of the NULL terminator as well

            execv(buf, argv);

            if (errno == EACCES) {
                res = EACCES;
            } else if (errno != ENOENT && errno != ENOTDIR) {
                return -1;
            }
        }

        if (!end) break;
        path = end + 1;
    }

    errno = res;
    return -1;
}