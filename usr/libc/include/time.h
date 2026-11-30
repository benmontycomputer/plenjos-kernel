#ifndef _TIME_H
#define _TIME_H 1

#include "plenjos/posix_types.h"
#include "plenjos/time.h" // timespec
#include "stddef.h"

struct tm {
    int tm_sec;
    int tm_min;   /* minutes after the hour [0-59] */
    int tm_hour;  /* hours since midnight [0-23] */
    int tm_mday;  /* day of the month [1-31] */
    int tm_mon;   /* months since January [0-11] */
    int tm_year;  /* years since 1900 */
    int tm_wday;  /* days since Sunday [0-6] */
    int tm_yday;  /* days since January 1 [0-365] */
    int tm_isdst; /* Daylight Savings Time flag */
};

time_t time(time_t *tloc);
struct tm *localtime(const time_t *timer);
struct tm *localtime_r(const time_t *restrict timer, struct tm *restrict result);
struct tm *gmtime_r(const time_t *restrict timer, struct tm *restrict result); // UTC

size_t strftime(char *restrict s, size_t maxsize, const char *restrict format, const struct tm *restrict timeptr);

#endif