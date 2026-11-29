#ifndef _STDIO_H
#define _STDIO_H 1

#include "plenjos/limits.h"
#include "stdarg.h"
#include "stddef.h"
#include "sys/types.h" // POSIX only; should be gated at some point

#include <stdbool.h>
#include <stdint.h>

/* Types */

typedef struct __FILE_STRUCT FILE;

typedef struct {
    ssize_t (*read)(FILE *stream, void *ptr, size_t total);
    ssize_t (*write)(FILE *stream, const void *ptr, size_t total);
    off_t (*seek)(FILE *stream, off_t off, int whence);
    int (*close)(FILE *stream);
} stream_ops_t;

struct __FILE_STRUCT {
    int fd;
    int flags; // __FILE_EOF | __FILE_ERR | __FILE_STATIC | __FILE_NOFD

    const stream_ops_t *ops;
    union {
        struct fmem_data {
            void *buf;
            size_t size; // Capacity of buf
            size_t len;  // Length of the contents; reads stop here
            size_t pos;
            int flags; // O_* flags, from the mode string
            bool should_free_buf_on_close;
        } fmem_data;
    };
};

#define __FILE_EOF    0x1
#define __FILE_ERR    0x2
#define __FILE_STATIC 0x4 // Don't free(); it is not from malloc
#define __FILE_NOFD   0x8

typedef struct {
    long int pos;
} fpos_t;

#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2

#define BUFSIZ       1024
#define EOF          (-1)
#define FOPEN_MAX    20
// TODO: should this be larger?
// This INCLUDES the null terminator (i.e., max filename strlen is FILENAME_MAX - 1)
#define FILENAME_MAX 256
#define L_tmpnam     20

// TODO: do we want to move these to kernel headers?
#define SEEK_CUR 1
#define SEEK_END 2
#define SEEK_SET 0

#define TMP_MAX 32767

extern FILE *stderr;
extern FILE *stdin;
extern FILE *stdout;

int vsnprintf(char *restrict s, size_t n, const char *restrict format, va_list ap);
int snprintf(char *restrict s, size_t n, const char *restrict format, ...);
int sprintf(char *restrict s, const char *restrict format, ...);

/* Wide character input */

/* Console & Basic I/O */

int vprintf(const char *restrict format, va_list ap);
void perror(const char *s);

int printf(const char *format, ...);
int putchar(int charc);
int puts(const char *str);

char *gets(char *str);
int backs(void);
int setcursor(bool curs);
int clear(void);

char getchar(void);

/* Files */

FILE *fopen(const char *filename, const char *mode);
FILE *fmemopen(void *restrict buf, size_t size, const char *restrict mode);
int fclose(FILE *stream);
size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream);
size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream);
int fseek(FILE *stream, long offset, int whence);
long ftell(FILE *stream);
int fgetc(FILE *stream);
int fputc(int c, FILE *stream);
int fputs(const char *restrict str, FILE *restrict stream);
ssize_t getdelim(char **restrict lineptr, size_t *restrict n, int delim, FILE *restrict stream);
ssize_t getline(char **restrict lineptr, size_t *restrict n, FILE *restrict stream);
int ferror(FILE *stream);
int feof(FILE *stream);
void clearerr(FILE *stream);
int fprintf(FILE *restrict stream, const char *restrict format, ...);
int vfprintf(FILE *restrict stream, const char *restrict format, va_list ap);
int fflush(FILE *stream);

#endif /* _STDIO_H */