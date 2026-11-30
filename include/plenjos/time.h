#ifndef _PLENJOS_TIME_H
#define _PLENJOS_TIME_H

#include "plenjos/posix_types.h"

struct timespec {
    time_t tv_sec; /* seconds */
    long tv_nsec;  /* nanoseconds */
};

#define CLOCK_REALTIME  0
#define CLOCK_MONOTONIC 1

#endif /* _PLENJOS_TIME_H */