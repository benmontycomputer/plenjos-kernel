#ifndef _PLENJOS_SYSCALL_H
#define _PLENJOS_SYSCALL_H 1

#include <stdint.h>

/*
 * Syscalls use the x86_64 `syscall` instruction:
 *   rax = call number, args = rdi, rsi, rdx, r10, r8, r9.
 *   rax becomes result, rcx and r11 are clobbered (by `syscall` instruction), all other registers are preserved.
 *
 * Calls returning a number return a negative errno value (see plenjos/errno.h) on failure, and calls returning a
 * pointer return NULL on failure instead.
 *
 * Calls that haven't been implemented in the kernel return -ENOSYS.
 *
 * "path" args are NUL-terminated user strings. Relative paths are resolved against the task's cwd.
 */

// Range of calls for the kernel to give to its fs routine
#define SYSCALL_FS_FIRST 0x01
#define SYSCALL_FS_LAST  0x3F

typedef enum {
    // Filesystem

    // ssize_t read(int fd, void *buf, size_t count)
    // Returns bytes read (0 = EOF), or -errno.
    SYSCALL_READ = 0x01,
    // ssize_t write(int fd, const void *buf, size_t count)
    // Returns bytes written, or -errno. A count of 0 returns 0 immediately.
    SYSCALL_WRITE,
    // int truncate(const char *path, off_t length)
    // Returns 0 or -errno.
    SYSCALL_TRUNCATE,
    // int ftruncate(int fd, off_t length)
    // Returns 0 or -errno.
    SYSCALL_FTRUNCATE,
    // int open(const char *path, syscall_open_flags_t flags, mode_t mode)
    // `mode` is only used when SYSCALL_OPEN_FLAG_CREATE is set. Returns the new fd, or -errno.
    SYSCALL_OPEN,
    // int dup2(int oldfd, int newfd);
    // Does nothing if oldfd == newfd
    SYSCALL_DUP2,
    // int close(int fd)
    // Returns 0 or -errno.
    SYSCALL_CLOSE,
    // int fstatat(int dirfd, const char *path, struct stat *buf, int flags)
    // dirfd may be AT_FDCWD. With AT_USE_DIRFD_NO_PATH in flags, `path` is ignored and dirfd itself is stat'd (fstat).
    // Returns 0 or -errno.
    SYSCALL_FSTATAT,
    // int faccessat(int dirfd, const char *path, int mode, int flags)
    // Same dirfd/AT_USE_DIRFD_NO_PATH rules as fstatat. Returns 0 or -errno.
    SYSCALL_FACCESSAT,
    // NOT IMPLEMENTED
    SYSCALL_POLL,
    // off_t lseek(int fd, off_t offset, int whence)
    // Returns the new offset, or -errno.
    SYSCALL_LSEEK,
    // ssize_t getdents(int fd, struct plenjos_dirent *buf, size_t nbytes)
    // Returns bytes written to buf (0 = end of directory), or -errno.
    SYSCALL_GETDENTS,
    // int mkdir(const char *path, mode_t mode)
    // Returns 0 or -errno.
    SYSCALL_MKDIR,
    // NOT IMPLEMENTED
    SYSCALL_RMDIR,
    // NOT IMPLEMENTED
    SYSCALL_RENAME,
    // NOT IMPLEMENTED
    SYSCALL_CHMOD,
    // NOT IMPLEMENTED
    SYSCALL_FCHMOD,
    // NOT IMPLEMENTED
    SYSCALL_CHOWN,
    // NOT IMPLEMENTED
    SYSCALL_FCHOWN,
    // NOT IMPLEMENTED
    SYSCALL_LCHOWN,
    // TODO: modify file's groups

    // ssize_t getcwd(char *buf, size_t size)
    // Copies the NUL-terminated cwd into buf. Returns 0 on success, -ERANGE if it (with the NUL) doesn't fit in
    // `size`, -EINVAL if size is 0, or another -errno.
    SYSCALL_GETCWD,
    // int chdir(const char *path)
    // Returns 0 or -errno.
    SYSCALL_CHDIR,
    // NOT IMPLEMENTED
    SYSCALL_FCHDIR,
    // NOT IMPLEMENTED
    SYSCALL_LINK,
    // NOT IMPLEMENTED
    SYSCALL_UNLINK,
    // NOT IMPLEMENTED
    SYSCALL_SYMLINK,
    // NOT IMPLEMENTED
    SYSCALL_READLINK,
    // int mount(const char *dev, const char *target)
    // Mounts the filesystem on block device `dev` at `target`. Root (uid 0) only (-EACCES otherwise).
    // Returns 0 or -errno.
    SYSCALL_MOUNT,
    // NOT IMPLEMENTED
    SYSCALL_UNMOUNT,

    // Other

    // void *memmap(void *hint, size_t length, syscall_memmap_flags_t flags)
    // Maps `length` bytes of zeroed anonymous memory (readable; SYSCALL_MEMMAP_FLAG_* for write/exec/fixed).
    // `hint` is the requested address; it is only required to be honoured with SYSCALL_MEMMAP_FLAG_FIXED.
    // Returns the mapped address, or NULL on failure.
    SYSCALL_MEMMAP = SYSCALL_FS_LAST + 1,
    // void *memmap_from_buffer(void *hint, size_t length, syscall_memmap_flags_t flags, const void *buf, size_t buflen)
    // Like memmap, but then copies `buflen` bytes from `buf` into the new mapping (clipped to the mapping's end).
    // Used for read-only mappings; this might be temporary. These should be protected from unmapping.
    // Returns the mapped address, or NULL on failure.
    SYSCALL_MEMMAP_FROM_BUFFER,
    // NOT IMPLEMENTED
    SYSCALL_MEMMAP_FILE,
    // NOT IMPLEMENTED
    // Currently only supports removing permissions, not adding them.
    SYSCALL_MEMPROTECT,
    // NOT IMPLEMENTED
    SYSCALL_ALLOC_PAGE,
    // fb_info_t *get_fb(fb_info_t *out)
    // Maps the framebuffer into the caller at a fixed address and fills `out` (must be page aligned and already
    // mapped). Returns `out`, or NULL on failure. TODO: no check whether the framebuffer is already in use.
    SYSCALL_GET_FB,
    // int print(const char *str)
    // Prints a string to the kernel console. Returns 0 or -errno.
    SYSCALL_PRINT,
    // void print_ptr(uint64_t value)
    // Prints `value` in hex to the kernel console (debugging aid). Return value is unspecified.
    SYSCALL_PRINT_PTR,
    // void sleep(uint64_t ms)
    // Blocks the calling task for at least `ms` milliseconds. Return value is unspecified.
    SYSCALL_SLEEP,

    // int shm_alloc(size_t len)
    SYSCALL_SHM_ALLOC,
    // void *shm_map
    SYSCALL_SHM_MAP,
    // NOT IMPLEMENTED
    SYSCALL_SHM_UNMAP,
    // NOT IMPLEMENTED
    SYSCALL_SHM_FREE,

    // void exit(void)
    // Terminates the calling task (no exit-status argument yet). Does not return.
    SYSCALL_EXIT,
    // NOT IMPLEMENTED (panics the kernel!)
    SYSCALL_EXIT_GROUP,

    // pid_t fork(void)
    // Returns the child's tid in the parent and 0 in the child, or -errno (e.g. -ENOMEM).
    SYSCALL_FORK,
    // int exec(const char *path, char *const argv[], char *const envp[], size_t argc, size_t envc)
    // argv/envp are arrays of argc/envc strings (at most 256 each). On success it does not return, because the
    // task's image is replaced. Returns -errno on failure.
    SYSCALL_EXEC,
    // int waitpid(pid_t pid)
    // Waits for the exit of the specified child, reaps it, and returns its result code. -ECHILD if `pid` is not a
    // child of the caller.
    SYSCALL_WAITPID,

    // int create_pty(int *master_fd, int *slave_fd, int flags) TODO: const struct winsize *ws
    // flags can be SYSCALL_OPEN_FLAG_NONBLOCK (but this only applies to master)
    SYSCALL_CREATE_PTY,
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

typedef uint8_t syscall_shm_flags_t;
#define SYSCALL_SHM_FLAG_READONLY_OTHERS 0x1

#endif /* _PLENJOS_SYSCALL_H */