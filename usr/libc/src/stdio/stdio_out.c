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

static void out_char(printf_out_t *out, char c) {
    if (out->stream) {
        fputc(c, out->stream);
    } else if (out->count + 1 < out->size) { // leave room for '\0'
        out->buf[out->count] = c;
    }
    out->count++;
}

static void out_str(printf_out_t *out, const char *str, size_t max_chars) {
    // Don't use strlen(): with a precision, str needn't be terminated
    for (size_t i = 0; i < max_chars && str[i]; i++) {
        out_char(out, str[i]);
    }
}

static char hex_indices[] = { '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'a', 'b', 'c', 'd', 'e', 'f' };

void fprintf_binary(printf_out_t *out, uint64_t binary) {
    char vals[64];

    int i = 0;

    while (binary || !i) {
        vals[i++] = hex_indices[binary & 0b1];
        binary    = binary >> 1;
    }

    while (i) {
        out_char(out, vals[--i]);
    }
}

// precision is minimum number of digits to print (pads with leading zeros)
void fprintf_int(printf_out_t *out, int num, uint16_t min_digits) {
    uint32_t adj = 0;

    char vals[((8 * sizeof(int)) + 9) / 10] = { 0 };

    if (num < 0) {
        adj = -num;
        out_char(out, '-');
    } else {
        adj = num;
    }

    int i = 0;

    while (adj || !i) {
        vals[i++]  = hex_indices[adj % 10];
        adj       /= 10;
    }

    if (min_digits > i) {
        while (min_digits > i) {
            vals[i++] = '0';
        }
    }

    while (i) {
        out_char(out, vals[--i]);
    }
}

void fprintf_uint(printf_out_t *out, uint32_t num) {
    uint32_t adj = num;

    char vals[((8 * sizeof(uint32_t)) + 9) / 10] = { 0 };

    int i = 0;

    while (adj || !i) {
        vals[i++]  = hex_indices[adj % 10];
        adj       /= 10;
    }

    while (i) {
        out_char(out, vals[--i]);
    }
}

void fprintf_long(printf_out_t *out, int64_t num, uint16_t min_digits) {
    uint64_t adj = 0;

    char vals[((8 * sizeof(int64_t)) + 9) / 10] = { 0 };

    if (num < 0) {
        adj = -num;
        out_char(out, '-');
    } else {
        adj = num;
    }

    int i = 0;

    while (adj || !i) {
        vals[i++]  = hex_indices[adj % 10];
        adj       /= 10;
    }

    if (min_digits > i) {
        while (min_digits > i) {
            vals[i++] = '0';
        }
    }

    while (i) {
        out_char(out, vals[--i]);
    }
}

void fprintf_ulong(printf_out_t *out, uint64_t num) {
    uint64_t adj = num;

    char vals[((8 * sizeof(uint64_t)) + 9) / 10] = { 0 };

    int i = 0;

    while (adj || !i) {
        vals[i++]  = hex_indices[adj % 10];
        adj       /= 10;
    }

    while (i) {
        out_char(out, vals[--i]);
    }
}

void fprintf_hex(printf_out_t *out, uint32_t hex, uint16_t pad_to) {
    uint64_t adj = (uint64_t)hex;

    out_str(out, "0x", 2);

    bool started_printing = false;
    for (int i = 0; i < 8; i++) {
        if (pad_to && (8 - i) > pad_to && ((adj & 0xf0000000) == 0) && !started_printing) {
            adj = (adj << 4);
            continue;
        }

        started_printing = true;

        out_char(out, hex_indices[(adj & 0xf0000000) >> 28]);

        adj = ((adj & 0x0fffffff) << 4);
    }
}

void fprintf_hex_long(printf_out_t *out, uint64_t hex, uint16_t pad_to) {
    uint64_t adj = hex;

    out_str(out, "0x", 2);

    bool started_printing = false;
    for (int i = 0; i < 16; i++) {
        if (pad_to && (16 - i) > pad_to && ((adj & 0xf000000000000000) == 0) && !started_printing) {
            adj = (adj << 4);
            continue;
        }

        started_printing = true;

        out_char(out, hex_indices[(adj & 0xf000000000000000) >> 60]);

        adj = ((adj & 0x0fffffffffffffff) << 4);
    }
}

int format_core(printf_out_t *out, const char *format, va_list ap) {
    for (int i = 0; format[i]; i++) {
        if (format[i] == '%') {
            i++;

            switch (format[i]) {
            case 'd': {
                fprintf_int(out, va_arg(ap, int), 0);
                break;
            }
            case 'i': {
                fprintf_int(out, va_arg(ap, int), 0);
                break;
            }
            case 'u': {
                fprintf_uint(out, (uint32_t)va_arg(ap, uint32_t));
                break;
            }
            case 'b': {
                fprintf_binary(out, va_arg(ap, uint64_t));
                break;
            }
            case 'B': {
                out_str(out, "0b", 2);
                fprintf_binary(out, va_arg(ap, uint64_t));
                break;
            }
            case 'f': {
                // fprintf_float(out, va_arg(ap, double), 6);
                break;
            }
            case 'c': {
                out_char(out, va_arg(ap, int));
                break;
            }
            case 's': {
                out_str(out, va_arg(ap, const char *), -1);
                break;
            }
            case 'x': {
                fprintf_hex(out, (uint32_t)va_arg(ap, uint32_t), 0);
                break;
            }
            case 'p': {
                fprintf_hex_long(out, (uint64_t)va_arg(ap, void *), 0);
                break;
            }
            case 'l': {
                i++;
                switch (format[i]) {
                case 'd':
                    fprintf_long(out, va_arg(ap, int64_t), 0);
                    break;
                case 'u':
                    fprintf_ulong(out, va_arg(ap, uint64_t));
                    break;
                default:
                    va_arg(ap, void *); // consume arg
                    break;
                }
                break;
            }
            case '.':
            case '0': {
                uint16_t precision = 0;
                // Precision specifier
                i++;
                while (format[i] >= '0' && format[i] <= '9') {
                    precision = (precision * 10) + (format[i] - '0');
                    i++;
                }

                switch (format[i]) {
                case 's':
                    out_str(out, va_arg(ap, const char *), precision);
                    break;
                case 'd':
                    fprintf_int(out, va_arg(ap, int), precision);
                    break;
                case 'f':
                    // fprintf_float(out, va_arg(ap, double), (uint8_t)precision);
                    break;
                case 'x':
                    fprintf_hex(out, (uint32_t)va_arg(ap, uint32_t), precision);
                    break;
                default:
                    va_arg(ap, void *); // consume arg
                    break;
                }
                break;
            }
            default:
                out_char(out, format[i]);
                break;
            }
        } else {
            out_char(out, format[i]);
        }
    }

    return 0;
}

// %d or %i for integers, %f for floating-point, %s for string, %c for char, %x for hex, %p for pointer, %ld for signed
// long, %lu for unsigned long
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