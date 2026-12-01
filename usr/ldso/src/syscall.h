#pragma once

#include "plenjos/stat.h"
#include "plenjos/syscall.h"
#include "plenjos/types.h"

#include <stddef.h>
#include <stdint.h>

void *syscall_memmap(void *hint, size_t length, syscall_memmap_flags_t flags);
void *syscall_memmap_from_buffer(void *hint, size_t length, syscall_memmap_flags_t flags, void *buffer,
                                 size_t buffer_length);
int syscall_memprotect(void *addr, size_t length, syscall_memmap_flags_t flags);
int syscall_open(const char *path, syscall_open_flags_t flags, mode_t mode_if_create);
ssize_t syscall_read(int fd, void *buf, size_t count);
int syscall_fstatat(int dirfd, const char *restrict pathname, struct stat *restrict buf, int flags);
int syscall_print(const char *str);
int syscall_print_ptr(uint64_t val);
int syscall_close(int fd);