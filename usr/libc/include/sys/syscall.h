#ifndef _LIBC_SYSCALL_H
#define _LIBC_SYSCALL_H 1

#include "plenjos/dev/fb.h"
#include "plenjos/dev/kbd.h"
#include "plenjos/dirent.h"
#include "plenjos/stat.h"
#include "plenjos/syscall.h"
#include "plenjos/types.h"
#include "types.h"

#include <stdint.h>

uint64_t syscall(uint64_t rax, uint64_t rdi, uint64_t rsi, uint64_t rdx, uint64_t r10, uint64_t r8, uint64_t r9);

int syscall_open(const char *path, syscall_open_flags_t flags, mode_t mode_if_create);
ssize_t syscall_read(int fd, void *buf, size_t count);
ssize_t syscall_write(int fd, const void *buf, size_t count);
off_t syscall_lseek(int fd, off_t offset, int whence);
int syscall_faccessat(int dirfd, const char *pathname, int mode, int flags);

ssize_t syscall_getdents(int fd, struct plenjos_dirent *buf, size_t nbytes);

int syscall_close(int fd);

int syscall_fstatat(int dirfd, const char *restrict pathname, struct stat *restrict buf, int flags);

int syscall_dup2(int oldfd, int newfd);

uint64_t syscall_get_fb(fb_info_t *out_fb_info);

void *syscall_memmap(void *hint, size_t length, syscall_memmap_flags_t flags);
void *syscall_memmap_from_buffer(void *hint, size_t length, syscall_memmap_flags_t flags, void *buffer,
                                 size_t buffer_length);

void syscall_sleep(uint32_t ms);

int syscall_print(const char *str);

int syscall_mkdir(const char *path, mode_t mode);

int syscall_chdir(const char *path);

// Yes, the size parameter should be ssize_t
ssize_t syscall_getcwd(char *buf, ssize_t size);

int syscall_mount(const char *dev, const char *target);

pid_t syscall_fork();
int syscall_exec(const char *path, char *const argv[], char *const envp[], size_t argc, size_t envc);

int syscall_waitpid(pid_t pid);

// Only O_NONBLOCK is valid
int syscall_create_pty(int *master_fd, int *slave_fd, syscall_open_flags_t flags);

_Noreturn void syscall_exit(int status);
_Noreturn void syscall_exit_group(int status);

int syscall_shm_alloc(size_t size, syscall_shm_flags_t flags);
void *syscall_shm_map(int id, void *hint, syscall_memmap_flags_t flags);
int syscall_shm_unmap(void *addr);
int syscall_shm_free(int id);

#endif /* _LIBC_SYSCALL_H */