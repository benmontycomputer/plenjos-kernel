#ifndef _PLENJOS_STAT_H
#define _PLENJOS_STAT_H 1

#include "plenjos/posix_stat.h"
#include "plenjos/time.h"
#include "plenjos/types.h"

#include <stdint.h>

// TODO: replace all instances of this with some combination of full perms and umask
// TODO: IMPORTANT: files should default to 0644
#define S_DFLT 0755 // Default mode for new files/directories: rwxr-xr-x

struct stat {
    dev_t st_dev;     /* Device ID of device containing file */
    ino_t st_ino;     /* File serial number */
    mode_t st_mode;   /* File type and mode */
    nlink_t st_nlink; /* Number of hard links */
    uid_t st_uid;     /* User ID of owner */
    gid_t st_gid;     /* Group ID of owner */
    dev_t st_rdev;    /* Device ID (if special file) */

    off_t st_size; /* Total size, in bytes */

    blksize_t st_blksize; /* Preferred I/O block size */
    blkcnt_t st_blocks;   /* Number of 512B blocks allocated */

    struct timespec st_atim; /* Last access */
    struct timespec st_mtim; /* Last modification */
    struct timespec st_ctim; /* Last status change */
};

// To be filled out more later
struct kstat {
    dev_t dev; // Device where this file is stored

    mode_t mode;
    uid_t uid;
    gid_t gid;

    dev_t rdev; // If block or character device, this is the dev_t for the endpoint

    off_t size;
};

#endif /* _PLENJOS_STAT_H */