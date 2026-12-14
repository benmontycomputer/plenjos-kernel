#include "syscall/syscall.h"

#include "arch/x86_64/common.h"
#include "arch/x86_64/cpuid/cpuid.h"
#include "arch/x86_64/gdt/gdt.h"
#include "devices/console/pty.h"
#include "devices/input/keyboard/keyboard.h"
#include "kernel.h"
#include "lib/kmalloc.h"
#include "lib/stdio.h"
#include "lib/string.h"
#include "mm/mm.h"
#include "plenjos/dev/fb.h"
#include "plenjos/errno.h"
#include "plenjos/syscall.h"
#include "proc/scheduler.h"
#include "proc/shm.h"
#include "proc/task.h"
#include "syscall/fs/syscall_fs.h"
#include "syscall/mem/memmap.h"
#include "syscall/syscall_helpers.h"
#include "timer/pit.h"
#include "timer/timer.h"

#include <stdint.h>

extern void *linker_elf_buf;

extern char *fb;
extern int fb_scanline, fb_width, fb_height, fb_bytes_per_pixel;

// Max number of argv (or envp) entries accepted by SYSCALL_EXEC
#define EXEC_MAX_ARGS 256

void syscall(registers_t *regs, task_t *task) {
    uint64_t call = CALL(regs);

    mm_t *mm = task->mm_to_use;

    if (call >= SYSCALL_FS_FIRST && call <= SYSCALL_FS_LAST) {
        syscall_handle_fs_call(regs, task, mm);
        goto ret;
    }

    switch (call) {
    case SYSCALL_GET_FB: {
        // arg1: pointer to struct for framebuffer data
        // Map the framebuffer into the currently loaded page table
        // TODO: check if framebuffer is in use
        int res = vmmap(virt_to_phys(fb), (void *)0x4000000000, (uint64_t)fb_scanline * (uint64_t)fb_height,
                        VMA_USER | VMA_RW | VMA_TYPE_NON_ANON, NULL, mm);
        if (res) {
            printf("syscall_get_fb: vmmap failed (res %d)\n", res);
            regs->rax = (uint64_t)res;
            break;
        }

        uint64_t arg1 = ARG1(regs);

        fb_info_t out = { 0 };

        memset(&out, 0, sizeof(fb_info_t));

        out.fb_bytes_per_pixel = fb_bytes_per_pixel;
        out.fb_ptr             = (char *)0x4000000000;
        out.fb_scanline        = fb_scanline;
        out.fb_width           = fb_width;
        out.fb_height          = fb_height;

        res = copy_to_user_buf((void *)arg1, &out, sizeof(out), false, mm);

        regs->rax = res ? (uint64_t)res : arg1;
        break;
    }
    case SYSCALL_MEMMAP: {
        // TODO: have some way of tracking what has been mapped so we can unmap it if the process doesn't unmap on exit
        // TODO: we also need a way of unmapping this

        // (syscall) virtaddr size flags
        uint64_t virt                = ARG1(regs);
        uint64_t size                = ARG2(regs);
        syscall_memmap_flags_t flags = ARG3(regs);

        regs->rax = (uint64_t)syscall_routine_memmap((void *)virt, (size_t)size, flags, mm);

        break;
    }
    case SYSCALL_MEMMAP_FROM_BUFFER: {
        // (syscall) virtaddr memsize flags bufptr bufsize
        uint64_t virt                = ARG1(regs);
        uint64_t size                = ARG2(regs);
        syscall_memmap_flags_t flags = ARG3(regs);
        void *buffer                 = (void *)ARG4(regs);
        size_t buffer_size           = (size_t)ARG5(regs);

        void *buf_tmp = kmalloc_heap(buffer_size);
        if (!buf_tmp) {
            printf("syscall_routine: failed to allocate kernel buffer for memmap from buffer syscall of %p bytes\n",
                   buffer_size);
            regs->rax = (uint64_t)-ENOMEM;
        } else {
            regs->rax = (uint64_t)copy_to_kernel_buf(buf_tmp, buffer, buffer_size, mm);

            if (regs->rax != 0) {
                printf("syscall_routine: failed to copy data from user buffer %p for task %s (tid %p), errno %d\n",
                       buffer, task->name, task->tid, (int)regs->rax);
                kfree_heap(buf_tmp);
                break;
            }

            regs->rax = (uint64_t)syscall_routine_memmap_from_buffer((void *)virt, (size_t)size, flags, buf_tmp,
                                                                     buffer_size, mm);
            kfree_heap(buf_tmp);
        }

        break;
    }
    // case SYSCALL_MEMMAP_FILE:
    case SYSCALL_PRINT: {
        const char *str_ptr = NULL;
        regs->rax           = handle_string_arg(ARG1(regs), &str_ptr, mm);

        if (str_ptr) {
            printf("%s", str_ptr);
            kfree_heap(str_ptr);
            regs->rax = 0;
        }
        break;
    }
    case SYSCALL_PRINT_PTR: {
        printf("%p", ARG1(regs));
        break;
    }
    case SYSCALL_SLEEP: {
        kthread_sleep_ms(ARG1(regs));
        break;
    }
    case SYSCALL_FORK: {
        task_fork(task, regs);
        break;
    }
    case SYSCALL_EXEC: {
        // libc: syscall_exec(path, argv, envp, argc, envc)
        const char *path = NULL;
        regs->rax        = handle_string_arg(ARG1(regs), &path, mm);

        if (!path) {
            break;
        }

        const uint64_t uargc = ARG4(regs);
        const uint64_t uenvc = ARG5(regs);
        char **kargv         = NULL;
        char **kenvp         = NULL;

        int args_res = handle_string_array_arg(ARG2(regs), uargc, EXEC_MAX_ARGS, &kargv, mm);
        if (!args_res) {
            args_res = handle_string_array_arg(ARG3(regs), uenvc, EXEC_MAX_ARGS, &kenvp, mm);
        }
        if (args_res) {
            free_string_array(kargv, uargc);
            kfree_heap(path);
            regs->rax = (uint64_t)(int64_t)args_res;
            break;
        }

        // execute() copies argv/envp onto the new stack, so they can be freed as soon as it returns
        int res = execute(path, task, (int)uargc, kargv, (int)uenvc, kenvp, regs);
        free_string_array(kargv, uargc);
        free_string_array(kenvp, uenvc);
        kfree_heap(path);

        // On success, regs now belong to the new program and must be left alone
        if (res) {
            regs->rax = res;
        }
        break;
    }
    case SYSCALL_WAITPID: {
        regs->rax = waitpid(task, (pid_t)ARG1(regs));
        break;
    }
    case SYSCALL_EXIT: {
        task_exit(task, (ARG1(regs) & 0xFF) << 8);
        cpu_scheduler_task();
    }
    case SYSCALL_EXIT_GROUP: {
        task_exit_group(task, (ARG1(regs) & 0xFF) << 8);
        cpu_scheduler_task();
    }
    case SYSCALL_SHM_ALLOC: {
        regs->rax = (uint64_t)syscall_routine_shm_alloc(ARG1(regs), ARG2(regs), task);
        break;
    }
    case SYSCALL_SHM_MAP: {
        regs->rax = (uint64_t)syscall_routine_shm_map(ARG1(regs), (void *)ARG2(regs), ARG3(regs), task, mm);
        break;
    }
    case SYSCALL_SHM_UNMAP: {
        regs->rax = (uint64_t)syscall_routine_shm_unmap(ARG1(regs), task, mm);
        break;
    }
    case SYSCALL_SHM_FREE: {
        regs->rax = (uint64_t)syscall_routine_shm_free(ARG1(regs), task);
        break;
    }
    case SYSCALL_CREATE_PTY: {
        // TODO: winsize
        if (ARG3(regs) & ~(uint64_t)SYSCALL_OPEN_FLAG_NONBLOCK) {
            regs->rax = (uint64_t)-EINVAL;
            break;
        }
        vfs_handle_t *master, *slave;
        struct pty *pty = pty_create();
        if (!pty) {
            regs->rax = (uint64_t)-ENOMEM;
            break;
        }

        int res = pty_open_master(pty, !!(ARG3(regs) & SYSCALL_OPEN_FLAG_NONBLOCK), &master);
        if (res) {
            regs->rax = (uint64_t)res;
            break;
        }

        // Slave opens blocking regardless of flags
        res = pty_open_slave(pty, 0, &slave);
        if (res) {
            vfs_close(master);
            regs->rax = (uint64_t)res;
            break;
        }

        int masterfd = task_handles_alloc_fd(task->handles, master);
        int slavefd  = task_handles_alloc_fd(task->handles, slave);

        int masterres = copy_to_user_buf((int *)ARG1(regs), &masterfd, sizeof(int), false, mm);
        int slaveres  = copy_to_user_buf((int *)ARG2(regs), &slavefd, sizeof(int), false, mm);

        if (masterfd < 0 || slavefd < 0 || masterres || slaveres) {
            if (masterfd >= 0) {
                task_handles_free_fd(task->handles, masterfd);
            } else {
                vfs_close(master);
            }
            if (slavefd >= 0) {
                task_handles_free_fd(task->handles, slavefd);
            } else {
                vfs_close(slave);
            }
            int zero = 0;
            if (!masterres) copy_to_user_buf((int *)ARG1(regs), &zero, sizeof(int), false, mm);
            if (!slaveres) copy_to_user_buf((int *)ARG2(regs), &zero, sizeof(int), false, mm);
            regs->rax = (uint64_t)-EMFILE;
            break;
        }

        regs->rax = 0;
        break;
    }
    default:
        regs->rax = -ENOSYS;
        break;
    }

ret:
    asm volatile("cli");
}

#define IA32_EFER  0xC0000080
#define IA32_STAR  0xC0000081
#define IA32_LSTAR 0xC0000082
#define IA32_FMASK 0xC0000084
#define EFER_SCE   (1ULL << 0)

#define SYSRET_BASE 0x10 // only used by sysretq, not iretq

extern void syscall_entry(void);

void syscall_init_cpu() {
    write_msr(IA32_EFER, read_msr(IA32_EFER) | EFER_SCE);

    // STAR[47:32] = kernel CS (SS = CS + 8); STAR[63:48] = sysret base
    write_msr(IA32_STAR, ((uint64_t)SYSRET_BASE << 48) | ((uint64_t)KERNEL_CS << 32));

    write_msr(IA32_LSTAR, (uint64_t)syscall_entry);

    // RFLAGS bits cleared on entry: IF (0x200), DF (0x400), TF (0x100), AC (0x40000)
    write_msr(IA32_FMASK, 0x200 | 0x400 | 0x100 | 0x40000);
}