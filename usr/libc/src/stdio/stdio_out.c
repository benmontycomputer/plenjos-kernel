#include "errno.h"
#include "stdint.h"
#include "stdio.h"
#include "string.h"

#include <stdarg.h>
#include <stdbool.h>

// #include "memory/mm.h"

FILE *stderr = NULL;
FILE *stdout = NULL;

static bool cursor;

typedef struct {
    FILE *stream; // NULL when writing to a buffer
    char *buf;
    size_t size;
    size_t count; // characters produced, including any that didn't fit
} printf_out_t;

// The flags, field width, and precision of one conversion
typedef struct {
    bool left;      // '-'
    bool plus;      // '+'
    bool space;     // ' '
    bool alt;       // '#'
    bool zero;      // '0'
    int width;      // 0 if none was given
    int precision;  // -1 if none was given
} format_spec_t;

static void out_char(printf_out_t *out, char c) {
    if (out->stream) {
        fputc(c, out->stream);
    } else if (out->count + 1 < out->size) { // leave room for '\0'
        out->buf[out->count] = c;
    }
    out->count++;
}

static void out_chars(printf_out_t *out, const char *str, size_t len) {
    for (size_t i = 0; i < len; i++) {
        out_char(out, str[i]);
    }
}

static void out_repeat(printf_out_t *out, char c, long times) {
    for (long i = 0; i < times; i++) {
        out_char(out, c);
    }
}

// Writes a prefix (a sign or "0x"), then `zeros` zeros, then the body, all padded out to the field width
static void out_field(printf_out_t *out, const format_spec_t *spec, const char *prefix, long zeros, const char *body,
                      size_t len) {
    size_t prefix_len = strlen(prefix);
    long padding      = (long)spec->width - (long)(prefix_len + len) - zeros;
    bool zero_pad     = spec->zero && !spec->left;

    if (!spec->left && !zero_pad) {
        out_repeat(out, ' ', padding);
    }
    out_chars(out, prefix, prefix_len);
    if (zero_pad) {
        out_repeat(out, '0', padding);
    }
    out_repeat(out, '0', zeros);
    out_chars(out, body, len);
    if (spec->left) {
        out_repeat(out, ' ', padding);
    }
}

static void out_integer(printf_out_t *out, format_spec_t spec, uint64_t value, unsigned base, bool upper,
                        const char *prefix) {
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    char buf[64]; // enough for 64 binary digits
    size_t start = sizeof(buf);
    while (value) {
        buf[--start]  = digits[value % base];
        value        /= base;
    }
    size_t len = sizeof(buf) - start;

    // The precision is the minimum number of digits, so a value of 0 with a precision of 0 prints no digits
    size_t min_digits = spec.precision < 0 ? 1 : (size_t)spec.precision;
    long zeros        = min_digits > len ? (long)(min_digits - len) : 0;

    // For octal, '#' means that the first digit must be a zero
    if (spec.alt && base == 8 && !zeros) {
        zeros = 1;
    }

    // The '0' flag is ignored if there is a precision
    if (spec.precision >= 0) {
        spec.zero = false;
    }

    out_field(out, &spec, prefix, zeros, buf + start, len);
}

// Reads a decimal number, advancing *format past it
static int parse_number(const char **format) {
    int num = 0;
    while (**format >= '0' && **format <= '9') {
        num = (num * 10) + (**format - '0');
        (*format)++;
    }
    return num;
}

// Supports the flags "-+ #0", a field width and precision (either may be '*'), the length modifiers hh, h, l, ll, j, z,
// and t, and the conversions d, i, u, o, x, X, c, s, p, and %. As extensions, %b and %B print a uint64_t in binary (%B
// adds "0b"). Floating-point conversions aren't supported.
int format_core(printf_out_t *out, const char *format, va_list ap) {
    while (*format) {
        if (*format != '%') {
            out_char(out, *format++);
            continue;
        }

        const char *conversion_start = format++;
        format_spec_t spec           = { .precision = -1 };

        // Flags
        for (;; format++) {
            if (*format == '-') {
                spec.left = true;
            } else if (*format == '+') {
                spec.plus = true;
            } else if (*format == ' ') {
                spec.space = true;
            } else if (*format == '#') {
                spec.alt = true;
            } else if (*format == '0') {
                spec.zero = true;
            } else {
                break;
            }
        }

        // Field width
        if (*format == '*') {
            format++;
            spec.width = va_arg(ap, int);
            if (spec.width < 0) {
                // A negative width is the '-' flag followed by a positive width
                spec.left  = true;
                spec.width = -spec.width;
            }
        } else {
            spec.width = parse_number(&format);
        }

        // Precision
        if (*format == '.') {
            format++;
            if (*format == '*') {
                format++;
                spec.precision = va_arg(ap, int);
                if (spec.precision < 0) spec.precision = -1; // as if there were none
            } else {
                spec.precision = parse_number(&format);
            }
        }

        // Length modifier
        bool wide  = false; // l, ll, j, z, and t are all 64-bit
        int shorts = 0;     // 1 for h, 2 for hh
        for (;; format++) {
            if (*format == 'l' || *format == 'j' || *format == 'z' || *format == 't') {
                wide = true;
            } else if (*format == 'h') {
                shorts++;
            } else {
                break;
            }
        }

        switch (*format) {
        case 'd':
        case 'i': {
            int64_t value = wide ? va_arg(ap, int64_t) : va_arg(ap, int);
            if (shorts == 1) value = (short)value;
            if (shorts >= 2) value = (signed char)value;

            const char *sign   = value < 0 ? "-" : spec.plus ? "+" : spec.space ? " " : "";
            uint64_t magnitude = value < 0 ? -(uint64_t)value : (uint64_t)value;
            out_integer(out, spec, magnitude, 10, false, sign);
            break;
        }
        case 'u':
        case 'o':
        case 'x':
        case 'X': {
            uint64_t value = wide ? va_arg(ap, uint64_t) : va_arg(ap, unsigned int);
            if (shorts == 1) value = (unsigned short)value;
            if (shorts >= 2) value = (unsigned char)value;

            unsigned base      = *format == 'u' ? 10 : *format == 'o' ? 8 : 16;
            const char *prefix = "";
            if (spec.alt && base == 16 && value) {
                prefix = *format == 'X' ? "0X" : "0x";
            }
            out_integer(out, spec, value, base, *format == 'X', prefix);
            break;
        }
        case 'b':
        case 'B': {
            uint64_t value = va_arg(ap, uint64_t);
            out_integer(out, spec, value, 2, false, *format == 'B' ? "0b" : "");
            break;
        }
        case 'p': {
            // Always show all 16 digits
            spec.precision = 16;
            out_integer(out, spec, (uint64_t)va_arg(ap, void *), 16, false, "0x");
            break;
        }
        case 'c': {
            char c    = (char)va_arg(ap, int);
            spec.zero = false;
            out_field(out, &spec, "", 0, &c, 1);
            break;
        }
        case 's': {
            const char *str = va_arg(ap, const char *);
            // Don't use strlen(): with a precision, str needn't be terminated
            size_t len = 0;
            while ((spec.precision < 0 || len < (size_t)spec.precision) && str[len]) len++;

            spec.zero = false;
            out_field(out, &spec, "", 0, str, len);
            break;
        }
        case '%':
            out_char(out, '%');
            break;
        default:
            // Unsupported or incomplete; print it as it was written
            out_chars(out, conversion_start, (size_t)(format - conversion_start));
            if (!*format) return 0;
            out_char(out, *format);
            break;
        }

        format++;
    }

    return 0;
}

// See format_core() for the supported conversions
int fprintf(FILE *stream, const char *format, ...) {
    va_list list;
    va_start(list, format);

    int res = vfprintf(stream, format, list);

    va_end(list);
    return res;
}

int printf(const char *format, ...) {
    va_list list;
    va_start(list, format);

    int res = vfprintf(stdout, format, list);

    va_end(list);
    return res;
}

int vsnprintf(char *restrict s, size_t n, const char *restrict format, va_list ap) {
    printf_out_t out = { .buf = s, .size = n };
    format_core(&out, format, ap);

    if (n) {
        s[out.count < n ? out.count : n - 1] = '\0';
    }

    return (int)out.count;
}

int snprintf(char *restrict s, size_t n, const char *restrict format, ...) {
    va_list ap;
    va_start(ap, format);
    int res = vsnprintf(s, n, format, ap);
    va_end(ap);
    return res;
}

int sprintf(char *restrict s, const char *restrict format, ...) {
    va_list ap;
    va_start(ap, format);
    int res = vsnprintf(s, SIZE_MAX, format, ap);
    va_end(ap);
    return res;
}

int vfprintf(FILE *restrict stream, const char *restrict format, va_list ap) {
    printf_out_t out = { .stream = stream };
    format_core(&out, format, ap);
    return ferror(stream) ? -1 : (int)out.count;
}

void perror(const char *s) {
    int err = errno; // writing could change it, so get this now

    if (s && *s) {
        fprintf(stderr, "%s: ", s);
    }
    fprintf(stderr, "%s\n", strerror(err));
}

int backs() {
    fputc('\b', stdout);

    return 0;
}

int setcursor(bool curs) {
    fputs(curs ? "\x1b[?12h" : "\x1b[?12l", stdout);

    return 0;
}

int clear() {
    fputs("\x1b[2J", stdout);

    return 0;
}

int putchar(int charc) {
    fputc(charc, stdout);

    return charc;
}

int puts(const char *str) {
    // TODO: is this safe? Why is fputs's str a __restrict__ but not puts? (both are correct)
    fputs(str, stdout);
    fputc('\n', stdout);

    return 0;
}

int fflush(FILE *stream) {
    // TODO: actually do something once files are buffered
    (void)stream;
    return 0;
}
