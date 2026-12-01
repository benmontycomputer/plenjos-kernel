#ifndef _PLENJOS_FCNTL_H
#define _PLENJOS_FCNTL_H 1

/**
 * Symbolic constants used in place of file descriptors for the *at() functions
 */
#define AT_FDCWD (-100) // Use the current working directory to determine the target of relative paths

/**
 * The following flags, while they share a prefix, each apply to a distinct set of functions:
 *   AT_EACCES: faccesat()
 *   AT_SYMLINK_NOFOLLOW: fstatat(), fchmodat(), fchownat(), and utimensat()
 *   AT_SYMLINK_FOLLOW: linkat()
 *   AT_REMOVEDIR: unlinkat()
 *   AT_USE_DIRFD_NO_PATH: all at() syscalls w/o a matching non-at partner (for now: faccessat, fstatat)
 */
#define AT_EACCESS           0x1  // Check access using effective user and group ID
#define AT_SYMLINK_NOFOLLOW  0x2  // Do not follow symbolic links
#define AT_SYMLINK_FOLLOW    0x4  // Follow symbolic links
#define AT_REMOVEDIR         0x8  // Remove directory instead of file
#define AT_USE_DIRFD_NO_PATH 0x10 // Use dirfd as the fd to stat, and no path

#endif /* _PLENJOS_FCNTL_H */