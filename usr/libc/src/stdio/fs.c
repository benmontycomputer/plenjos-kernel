#pragma once

#include "errno.h"
#include "fcntl.h"
#include "stdio.h"
#include "stdio_internal.h"
#include "stdlib.h"
#include "string.h"
#include "sys/syscall.h"
#include "sys/types.h"

static int file_ops_close(FILE *stream) {
    if (close(stream->fd) < 0) {
        return EOF;
    }

    return 0;
}

static ssize_t file_ops_read(FILE *stream, void *ptr, size_t total) {
    char *p     = ptr;
    size_t done = 0;

    while (done < total) {
        ssize_t n = read(stream->fd, p + done, total - done);
        if (n < 0) {
            stream->flags |= __FILE_ERR; // read() has set errno
            break;
        }
        if (n == 0) {
            stream->flags |= __FILE_EOF;
            break;
        }
        done += (size_t)n;
    }

    return done;
}

static ssize_t file_ops_write(FILE *stream, const void *ptr, size_t total) {
    const char *p = ptr;
    size_t done   = 0;

    while (done < total) {
        ssize_t n = write(stream->fd, p + done, total - done);
        if (n <= 0) {
            stream->flags |= __FILE_ERR; // write() has set errno if n < 0
            break;
        }
        done += (size_t)n;
    }

    return done;
}

static off_t file_ops_seek(FILE *stream, off_t off, int whence) {
    return lseek(stream->fd, off, whence);
}

const stream_ops_t __file_ops = {
    .close = file_ops_close,
    .read  = file_ops_read,
    .write = file_ops_write,
    .seek  = file_ops_seek,
};

static int fmem_ops_close(FILE *stream) {
    if (stream->fmem_data.should_free_buf_on_close) {
        free(stream->fmem_data.buf);
    }
    return 0;
}

static ssize_t fmem_ops_read(FILE *stream, void *ptr, size_t total) {
    if ((stream->fmem_data.flags & O_ACCMODE) == O_WRONLY) {
        errno          = EBADF;
        stream->flags |= __FILE_ERR;
        return 0;
    }

    const char *buf = stream->fmem_data.buf;
    size_t pos      = stream->fmem_data.pos;
    size_t len      = stream->fmem_data.len;

    size_t available = pos < len ? len - pos : 0;
    size_t count     = total < available ? total : available;

    memcpy(ptr, buf + pos, count);
    stream->fmem_data.pos = pos + count;

    if (count < total) {
        stream->flags |= __FILE_EOF;
    }

    return (ssize_t)count;
}

static ssize_t fmem_ops_write(FILE *stream, const void *ptr, size_t total) {
    int mode = stream->fmem_data.flags;

    if ((mode & O_ACCMODE) == O_RDONLY) {
        errno          = EBADF;
        stream->flags |= __FILE_ERR;
        return 0;
    }

    char *buf   = stream->fmem_data.buf;
    size_t size = stream->fmem_data.size;
    // In append mode, writes always go to the end of the contents
    size_t pos  = (mode & O_APPEND) ? stream->fmem_data.len : stream->fmem_data.pos;

    // The buffer never grows
    size_t room  = pos < size ? size - pos : 0;
    size_t count = total < room ? total : room;

    memcpy(buf + pos, ptr, count);
    pos                   += count;
    stream->fmem_data.pos  = pos;

    if (pos > stream->fmem_data.len) {
        stream->fmem_data.len = pos;
        // Terminate the contents, if there is room
        if (pos < size) {
            buf[pos] = '\0';
        }
    }

    if (count < total) {
        errno          = ENOSPC;
        stream->flags |= __FILE_ERR;
    }

    return (ssize_t)count;
}

static off_t fmem_ops_seek(FILE *stream, off_t off, int whence) {
    off_t base;

    switch (whence) {
    case SEEK_CUR:
        base = (off_t)stream->fmem_data.pos;
        break;
    case SEEK_END:
        base = (off_t)stream->fmem_data.len;
        break;
    case SEEK_SET:
        base = 0;
        break;
    case SEEK_DATA:
    case SEEK_HOLE:
    default:
        errno = EINVAL;
        return -1;
    }

    off_t pos;
    if (__builtin_add_overflow(base, off, &pos) || pos > (off_t)stream->fmem_data.size || pos < 0) {
        errno = EINVAL;
        return -1;
    }

    stream->fmem_data.pos = pos;
    return pos;
}

const stream_ops_t __fmem_ops = {
    .close = fmem_ops_close,
    .read  = fmem_ops_read,
    .write = fmem_ops_write,
    .seek  = fmem_ops_seek,
};

static int fopen_flags(const char *mode) {
    int flags;
    switch (mode[0]) {
    case 'r':
        flags = O_RDONLY;
        break;
    case 'w':
        flags = O_WRONLY | O_CREAT | O_TRUNC;
        break;
    case 'a':
        flags = O_WRONLY | O_CREAT | O_APPEND;
        break;
    default:
        errno = EINVAL;
        return -1;
    }

    for (const char *p = mode + 1; *p; p++) {
        switch (*p) {
        case '+':
            flags = (flags & ~O_ACCMODE) | O_RDWR;
            break;
        case 'x':
            flags |= O_EXCL;
            break;
        case 'e':
            flags |= O_CLOEXEC;
            break;
        default:
            break;
        }
    }

    return flags;
}

FILE *fopen(const char *filename, const char *mode_str) {
    int flags = fopen_flags(mode_str);
    if (flags < 0) return NULL;

    // TODO: set mode correctly instead of 0666
    int open_res = open(filename, flags, 0666);

    if (open_res >= 0) {
        FILE *file = (FILE *)malloc(sizeof(FILE));
        if (!file) {
            close(open_res);
            errno = ENOMEM;
            return NULL;
        }

        file->fd    = (size_t)open_res;
        file->flags = 0;
        file->ops   = &__file_ops;
        return file;
    }

    return NULL;
}

FILE *fmemopen(void *restrict buf, size_t size, const char *restrict mode) {
    int flags = fopen_flags(mode);
    if (flags < 0) return NULL;

    FILE *stream = malloc(sizeof(FILE));
    if (!stream) {
        errno = ENOMEM;
        return NULL;
    }

    bool should_free_buf_on_close = false;
    if (!buf) {
        should_free_buf_on_close = true;
        buf                      = malloc(size);
        if (buf) memset(buf, 0, size);
    }

    if (!buf) {
        free(stream);
        errno = ENOMEM;
        return NULL;
    }

    char *chars = buf;
    size_t len  = size;
    if (flags & O_TRUNC) { // "w": start empty
        len = 0;
        if (size) chars[0] = '\0';
    } else if (flags & O_APPEND) { // "a": up to the first '\0'
        len = 0;
        while (len < size && chars[len]) len++;
    }

    stream->fd        = -1;
    stream->flags     = __FILE_NOFD;
    stream->fmem_data = (struct fmem_data) {
        .buf                      = buf,
        .size                     = size,
        .len                      = len,
        .pos                      = (flags & O_APPEND) ? len : 0,
        .flags                    = flags,
        .should_free_buf_on_close = should_free_buf_on_close,
    };
    stream->ops = &__fmem_ops;

    return stream;
}

int fclose(FILE *stream) {
    if (!stream) {
        errno = EINVAL;
        return EOF;
    };

    int res = stream->ops->close(stream);
    if (!(stream->flags & __FILE_STATIC)) free(stream);
    return res;
}

size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream) {
    if (size == 0 || nmemb == 0) {
        return 0;
    }

    size_t total;
    if (__builtin_mul_overflow(size, nmemb, &total)) {
        errno          = EINVAL;
        stream->flags |= __FILE_ERR;
        return 0;
    }

    ssize_t res = stream->ops->read(stream, ptr, total);
    if (res < 0) return res;
    return res / size;
}

size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream) {
    if (size == 0 || nmemb == 0) {
        return 0;
    }

    size_t total;
    if (__builtin_mul_overflow(size, nmemb, &total)) {
        errno          = EINVAL;
        stream->flags |= __FILE_ERR;
        return 0;
    }

    ssize_t res = stream->ops->write(stream, ptr, total);
    if (res < 0) return res;
    return res / size;
}

int fseek(FILE *stream, long offset, int whence) {
    if (!stream->ops->seek) {
        errno = ESPIPE; // Not seekable
        return -1;
    }

    off_t res = stream->ops->seek(stream, offset, whence);

    if (res < 0) return -1;
    stream->flags &= ~__FILE_EOF;
    return 0;
}

long ftell(FILE *stream) {
    if (!stream->ops->seek) {
        errno = ESPIPE; // Not seekable
        return -1;
    }

    return stream->ops->seek(stream, 0, SEEK_CUR);
}

// TODO: do we want to buffer this or something? It seems really inefficient to do a syscall for every character.
int fgetc(FILE *stream) {
    unsigned char ch;
    if (stream->ops->read(stream, &ch, 1) != 1) {
        return EOF; // The read function sets the error or end-of-file flag
    }

    return (int)ch;
}

int fputc(int c, FILE *stream) {
    size_t res = fwrite(&c, sizeof(unsigned char), 1, stream);
    if (res) return (int)(char)c;
}

int fputs(const char *restrict str, FILE *restrict stream) {
    return fwrite(str, sizeof(unsigned char), strlen(str), stream);
}

ssize_t getdelim(char **restrict lineptr, size_t *restrict n, int delim, FILE *restrict stream) {
    if (!lineptr || !n || !stream) {
        errno = EINVAL;
        return -1;
    }

    if (!*lineptr || *n == 0) {
        // malloc() a buffer
        *n       = 128;
        *lineptr = malloc(*n);
        if (!*lineptr) {
            errno = ENOMEM;
            return -1;
        }
    }

    size_t len = 0;
    int c;
    while ((c = fgetc(stream)) != EOF) {
        if (len + 2 > *n) {
            // Not enough room for new char + terminator
            size_t cap = *n * 2;
            char *p    = realloc(*lineptr, cap);
            if (!p) {
                errno = ENOMEM;
                return -1;
            }
            *lineptr = p;
            *n       = cap;
        }

        (*lineptr)[len++] = (char)c;
        if (c == delim) {
            break;
        }
    }

    if (len == 0) {
        return -1;
    }

    (*lineptr)[len] = '\0';
    return (ssize_t)len;
}

ssize_t getline(char **restrict lineptr, size_t *restrict n, FILE *restrict stream) {
    return getdelim(lineptr, n, '\n', stream);
}

int ferror(FILE *stream) {
    return (stream->flags & __FILE_ERR) != 0;
}

int feof(FILE *stream) {
    return (stream->flags & __FILE_EOF) != 0;
}

void clearerr(FILE *stream) {
    stream->flags &= ~(__FILE_ERR | __FILE_EOF);
}