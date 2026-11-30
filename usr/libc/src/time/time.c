#include "time.h"

#include "errno.h"
#include "limits.h"
#include "stdint.h"
#include "sys/syscall.h"

time_t time(time_t *tloc) {
    time_t res = -ENOSYS; /* TODO: implement time */
    if (res < 0) {
        errno = (int)-res;
        return (time_t)-1;
    }

    if (tloc) {
        *tloc = res;
    }
    return res;
}

struct tm *gmtime_r(const time_t *restrict timer, struct tm *restrict out) {
    int64_t days = *timer / 86400;
    int64_t secs = *timer % 86400;
    if (secs < 0) { // round toward the earlier day for times before 1970
        secs += 86400;
        days--;
    }

    // Years are counted from 1 March, which puts the leap day at the end
    int64_t z     = days + 719468;                      // days since 1 March of year 0
    int64_t era   = (z >= 0 ? z : z - 146096) / 146097; // 400-year cycles
    int64_t doe   = z - era * 146097;
    int64_t yoe   = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy   = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp    = (5 * doy + 2) / 153; // 0 = March
    int64_t day   = doy - (153 * mp + 2) / 5 + 1;
    int64_t month = mp < 10 ? mp + 3 : mp - 9;
    int64_t year  = yoe + era * 400 + (month <= 2);

    if (year - 1900 > INT_MAX || year - 1900 < INT_MIN) {
        errno = EOVERFLOW;
        return NULL;
    }
    int leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);

    *out = (struct tm) {
        .tm_sec  = (int)(secs % 60),
        .tm_min  = (int)(secs / 60 % 60),
        .tm_hour = (int)(secs / 3600),
        .tm_mday = (int)day,
        .tm_mon  = (int)(month - 1),
        .tm_year = (int)(year - 1900),
        .tm_wday = (int)((days % 7 + 11) % 7), // 1 January 1970 was a Thursday
        .tm_yday = (int)(month > 2 ? doy + 59 + leap : doy - 306),
    };
    return out; // unnamed fields, including tm_isdst, are zero
}

struct tm *localtime_r(const time_t *restrict timer, struct tm *restrict out) {
    return gmtime_r(timer, out); // no time zones yet
}

struct tm *localtime(const time_t *timer) {
    static struct tm result;
    return localtime_r(timer, &result);
}

// ===== strftime (C locale only) =====

typedef struct {
    char *s;
    size_t max;
    size_t len; // characters produced, including any that didn't fit
} time_out_t;

static const char *const day_names[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char *const month_names[] = { "January", "February", "March",     "April",   "May",      "June",
                                           "July",    "August",   "September", "October", "November", "December" };

static void put_char(time_out_t *out, char c) {
    if (out->len < out->max) out->s[out->len] = c;
    out->len++;
}

static void put_str(time_out_t *out, const char *str) {
    while (*str) put_char(out, *str++);
}

// Writes at most max_chars characters of names[index], or "?" if the field is out of range
static void put_name(time_out_t *out, const char *const *names, int count, int index, int max_chars) {
    if (index < 0 || index >= count) {
        put_char(out, '?');
        return;
    }
    for (int i = 0; i < max_chars && names[index][i]; i++) put_char(out, names[index][i]);
}

// width is the minimum number of characters, filled on the left with pad
static void put_num(time_out_t *out, int64_t value, int width, char pad) {
    char digits[20];
    int n      = 0;
    uint64_t u = value < 0 ? -(uint64_t)value : (uint64_t)value;
    do {
        digits[n++]  = (char)('0' + u % 10);
        u           /= 10;
    } while (u);

    if (value < 0) {
        put_char(out, '-');
        width--;
    }
    while (width-- > n) put_char(out, pad);
    while (n) put_char(out, digits[--n]);
}

static int days_in_year(int64_t year) {
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0) ? 366 : 365;
}

// ISO 8601: weeks start on Monday, and a week belongs to the year that contains its Thursday
static void iso_week(const struct tm *tm, int64_t *year_out, int *week_out) {
    int64_t year = (int64_t)tm->tm_year + 1900;
    int thursday = tm->tm_yday - (tm->tm_wday + 6) % 7 + 3; // day of the year of this week's Thursday

    if (thursday < 0) {
        year--;
        thursday += days_in_year(year);
    } else if (thursday >= days_in_year(year)) {
        thursday -= days_in_year(year);
        year++;
    }

    *year_out = year;
    *week_out = thursday / 7 + 1;
}

static void format_time(time_out_t *out, const char *format, const struct tm *tm) {
    int64_t year = (int64_t)tm->tm_year + 1900;
    int hour12   = tm->tm_hour % 12 ? tm->tm_hour % 12 : 12;
    int year2    = (int)((year % 100 + 100) % 100);

    for (; *format; format++) {
        if (*format != '%') {
            put_char(out, *format);
            continue;
        }

        format++;
        // The E and O modifiers select alternative forms, which the C locale doesn't have
        if (*format == 'E' || *format == 'O') format++;

        int64_t iso_year;
        int week;

        switch (*format) {
        case 'a':
            put_name(out, day_names, 7, tm->tm_wday, 3);
            break;
        case 'A':
            put_name(out, day_names, 7, tm->tm_wday, 9);
            break;
        case 'b':
        case 'h':
            put_name(out, month_names, 12, tm->tm_mon, 3);
            break;
        case 'B':
            put_name(out, month_names, 12, tm->tm_mon, 9);
            break;
        case 'c':
            format_time(out, "%a %b %e %H:%M:%S %Y", tm);
            break;
        case 'C':
            put_num(out, (year - year2) / 100, 2, '0');
            break;
        case 'd':
            put_num(out, tm->tm_mday, 2, '0');
            break;
        case 'D':
        case 'x':
            format_time(out, "%m/%d/%y", tm);
            break;
        case 'e':
            put_num(out, tm->tm_mday, 2, ' ');
            break;
        case 'F':
            format_time(out, "%Y-%m-%d", tm);
            break;
        case 'g':
            iso_week(tm, &iso_year, &week);
            put_num(out, (iso_year % 100 + 100) % 100, 2, '0');
            break;
        case 'G':
            iso_week(tm, &iso_year, &week);
            put_num(out, iso_year, 1, '0');
            break;
        case 'H':
            put_num(out, tm->tm_hour, 2, '0');
            break;
        case 'I':
            put_num(out, hour12, 2, '0');
            break;
        case 'j':
            put_num(out, (int64_t)tm->tm_yday + 1, 3, '0');
            break;
        case 'm':
            put_num(out, (int64_t)tm->tm_mon + 1, 2, '0');
            break;
        case 'M':
            put_num(out, tm->tm_min, 2, '0');
            break;
        case 'n':
            put_char(out, '\n');
            break;
        case 'p':
            put_str(out, tm->tm_hour < 12 ? "AM" : "PM");
            break;
        case 'r':
            format_time(out, "%I:%M:%S %p", tm);
            break;
        case 'R':
            format_time(out, "%H:%M", tm);
            break;
        case 'S':
            put_num(out, tm->tm_sec, 2, '0');
            break;
        case 't':
            put_char(out, '\t');
            break;
        case 'T':
        case 'X':
            format_time(out, "%H:%M:%S", tm);
            break;
        case 'u':
            put_num(out, tm->tm_wday ? tm->tm_wday : 7, 1, '0');
            break;
        case 'U':
            put_num(out, (tm->tm_yday + 7 - tm->tm_wday) / 7, 2, '0');
            break;
        case 'V':
            iso_week(tm, &iso_year, &week);
            put_num(out, week, 2, '0');
            break;
        case 'w':
            put_num(out, tm->tm_wday, 1, '0');
            break;
        case 'W':
            put_num(out, (tm->tm_yday + 7 - (tm->tm_wday + 6) % 7) / 7, 2, '0');
            break;
        case 'y':
            put_num(out, year2, 2, '0');
            break;
        case 'Y':
            put_num(out, year, 1, '0');
            break;
        case 'z':
            put_str(out, "+0000");
            break; // no time zones yet, so always UTC
        case 'Z':
            put_str(out, "UTC");
            break;
        case '%':
            put_char(out, '%');
            break;
        case '\0': // a lone '%' at the end
            put_char(out, '%');
            return;
        default: // unknown: copy it unchanged
            put_char(out, '%');
            put_char(out, *format);
            break;
        }
    }
}

size_t strftime(char *restrict s, size_t maxsize, const char *restrict format, const struct tm *restrict timeptr) {
    time_out_t out = { .s = s, .max = maxsize };
    format_time(&out, format, timeptr);

    // The result and its terminator must both fit
    if (out.len >= maxsize) {
        return 0;
    }

    s[out.len] = '\0';
    return out.len;
}