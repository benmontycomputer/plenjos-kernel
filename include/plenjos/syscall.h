#ifndef _PLENJOS_SYSCALL_H
#define _PLENJOS_SYSCALL_H 1

#include <stdint.h>

#define SYSCALL_FS_FIRST 0x01
#define SYSCALL_FS_LAST  0x3F

typedef enum {
    // Filesystem
    SYSCALL_READ = 0x01,
    SYSCALL_WRITE,
    SYSCALL_TRUNCATE,
    SYSCALL_FTRUNCATE,
    SYSCALL_OPEN,
    SYSCALL_CLOSE,
    SYSCALL_FSTATAT,
    SYSCALL_FACCESSAT,
    SYSCALL_POLL,
    SYSCALL_LSEEK,
    SYSCALL_GETDENTS,
    SYSCALL_MKDIR,
    SYSCALL_RMDIR,
    SYSCALL_RENAME,
    SYSCALL_CHMOD,
    SYSCALL_FCHMOD,
    SYSCALL_CHOWN,
    SYSCALL_FCHOWN,
    SYSCALL_LCHOWN,
    // TODO: modify file's groups
    SYSCALL_GETCWD,
    SYSCALL_CHDIR,
    SYSCALL_FCHDIR,
    SYSCALL_LINK,
    SYSCALL_UNLINK,
    SYSCALL_SYMLINK,
    SYSCALL_READLINK,
    SYSCALL_MOUNT,
    SYSCALL_UNMOUNT,

    // Other
    SYSCALL_MEMMAP = SYSCALL_FS_LAST + 1,
    SYSCALL_MEMMAP_FROM_BUFFER, // Used for read-only mappings; this might be temporary. These should be protected from
                                // unmapping.
    SYSCALL_MEMMAP_FILE,
    SYSCALL_MEMPROTECT, // Currently only supports removing permissions, not adding them.
    SYSCALL_ALLOC_PAGE,
    SYSCALL_GET_FB,
    SYSCALL_GET_KB,
    SYSCALL_PRINT,
    SYSCALL_PRINT_PTR,
    SYSCALL_KB_READ,
    SYSCALL_SLEEP,

    SYSCALL_EXIT,
    SYSCALL_EXIT_GROUP,

    SYSCALL_FORK,
    SYSCALL_EXEC,
    SYSCALL_WAITTID, // Waits for exit of specified child
} syscalls_call;

typedef uint32_t syscall_open_flags_t;

/* Access flags */
#define SYSCALL_OPEN_FLAG_WRITE 0x00001
#define SYSCALL_OPEN_FLAG_READ  0x00002
#define SYSCALL_OPEN_FLAG_EX    0x00004

/* Create flags */
#define SYSCALL_OPEN_FLAG_CREATE    0x00010
#define SYSCALL_OPEN_FLAG_DIRECTORY 0x00020
#define SYSCALL_OPEN_FLAG_EXCL      0x00040
#define SYSCALL_OPEN_FLAG_NOCTTY    0x00080
#define SYSCALL_OPEN_FLAG_TRUNC     0x00100
#define SYSCALL_OPEN_FLAG_CLOEXEC   0x00200
#define SYSCALL_OPEN_FLAG_CLOFORK   0x00400
#define SYSCALL_OPEN_FLAG_NOFOLLOW  0x00800
#define SYSCALL_OPEN_FLAG_TTY_INIT  0x01000

/* File status flags */
#define SYSCALL_OPEN_FLAG_APPEND   0x00008
#define SYSCALL_OPEN_FLAG_NONBLOCK 0x02000
#define SYSCALL_OPEN_FLAG_SYNC     0x04000
#define SYSCALL_OPEN_FLAG_DSYNC    0x08000
#define SYSCALL_OPEN_FLAG_RSYNC    0x10000
// TODO: truncate syscall

typedef uint8_t syscall_memmap_flags_t;

// #define SYSCALL_MEMMAP_FLAG_RD 0x1 // Read is implied
#define SYSCALL_MEMMAP_FLAG_WR    0x1
#define SYSCALL_MEMMAP_FLAG_EX    0x2
#define SYSCALL_MEMMAP_FLAG_FIXED 0x4

#endif /* _PLENJOS_SYSCALL_H */