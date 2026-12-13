#include "proc/task.h"

#include "arch/x86_64/apic/apic.h"
#include "arch/x86_64/apic/ioapic.h"
#include "arch/x86_64/common.h"
#include "arch/x86_64/gdt/gdt.h"
#include "arch/x86_64/gdt/tss.h"
#include "arch/x86_64/idt.h"
#include "arch/x86_64/irq.h"
#include "cpu/cpu.h"
#include "exec/elf.h"
#include "lib/kmalloc.h"
#include "lib/special_mem/fixed_size_allocator.h"
#include "lib/stdio.h"
#include "lib/string.h"
#include "lib/structures/rbtree.h"
#include "mm/mm.h"
#include "proc/scheduler.h"
#include "syscall/syscall_helpers.h"
#include "vfs/fscache.h"

#include <stdint.h>

extern char __kernel_start[];
extern char __kernel_end[];

// Largest executable (or dynamic linker) we are willing to read into memory
#define EXEC_MAX_FILE_SIZE (64ULL << 20)
// Longest path we'll copy onto the new task's stack (it has to fit in the top stack page with the argv block)
#define EXEC_MAX_PATH      2048

#define DEFAULT_FLAGS 0x202 // Enable interrupts

static volatile pid_t next_tid = 1;

static fixed_size_allocator_t _task_fsa  = FSA_DEFAULT(sizeof(task_t));
static fixed_size_allocator_t _group_fsa = FSA_DEFAULT(sizeof(thread_group_t));

static int tgid_cmp(const rbnode_t *a, const rbnode_t *b) {
    thread_group_t *ga = (thread_group_t *)a;
    thread_group_t *gb = (thread_group_t *)b;

    return (ga->tgid > gb->tgid) - (ga->tgid < gb->tgid);
}

static rbtree_t tgid_tree = { 0 };

// TODO: convert this to rwlock
static mutex tasklist_locked = MUTEX_INIT;
static bool tasklist_int     = false;

// Lock and unlock tasklist DO handle saving/restoring IRQs
static void lock_tasklist() {
    bool _i = irq_save();
    mutex_lock(&tasklist_locked);
    tasklist_int = _i;
}

static void unlock_tasklist() {
    mutex_unlock(&tasklist_locked);
    irq_restore(tasklist_int);
}

thread_group_t *thread_group_new(thread_group_t *parent, bool is_kthread) {
    if (!tgid_tree.cmp) {
        rbtree_init(&tgid_tree, tgid_cmp);
    }

    thread_group_t *group = fsa_alloc(&_group_fsa);
    if (!group) {
        kout(KERNEL_WARN, "OOM: thread_group_new(): fsa_alloc() failed!\n");
        return NULL;
    }
    group->tgid     = __atomic_fetch_add(&next_tid, 1, __ATOMIC_SEQ_CST);
    group->child_wq = (wait_queue_t)WQ_INIT;

    if (!is_kthread && !parent && group->tgid != 1) {
        panic("thread_group_new(): parent is NULL, this isn't a kthread, but the group doesn't have tgid 1!\n");
    }

    lock_tasklist();
    group->parent = parent;
    if (parent) {
        if (parent->children) parent->children->prev = group;
        group->next      = parent->children;
        parent->children = group;
    }

    rbtree_insert(&tgid_tree, &group->rbnode);
    unlock_tasklist();

    return group;
}

task_t *create_task(const char *name, mm_t *mm, task_handles_t *handles, task_shm_t *shm, task_fs_t *fs,
                    thread_group_t *group, bool leader) {
    if (!mm || !handles || !shm || !fs || !group) {
        kout(KERNEL_PANIC, "create_task(): mm (%p) or handles (%p) or shm (%p) or fs (%p) or group (%p) was NULL!\n",
             mm, handles, shm, fs, group);
    }

    task_t *task = (task_t *)fsa_alloc(&_task_fsa);
    if (!task) {
        kout(KERNEL_WARN, "create_task(): fsa_alloc() returned NULL (OOM?)\n");
        return NULL;
    }

    task->kstack_top = (void *)alloc_kstack();
    if (!task->kstack_top) {
        kout(KERNEL_WARN, "create_task(): alloc_kstack() returned NULL (OOM?)\n");
        fsa_free(&_task_fsa, task);
        return NULL;
    }

    if (name) {
        strncpy(task->name, name, TASK_NAME_LEN);
        task->name[TASK_NAME_LEN - 1] = '\0';
    } else {
        task->name[0] = 0;
    }

    task->uid = 0;

    task->state = BLOCKED;

    task->tid = leader ? group->tgid : __atomic_fetch_add(&next_tid, 1, __ATOMIC_SEQ_CST);

    task->mm        = mm;
    task->mm_to_use = mm;
    task->handles   = handles;
    task->shm       = shm;
    task->fs        = fs;
    task->group     = group;

    lock_tasklist();
    if (group->group_exiting) {
        unlock_tasklist();
        free_kstack((uint64_t)task->kstack_top);
        fsa_free(&_task_fsa, task);
        return NULL;
    }
    task->next_thread = group->threads;
    if (group->threads) group->threads->prev_thread = task;
    group->threads = task;
    group->live_threads++;
    unlock_tasklist();

    return task;
}

static void reparent_children_nolock(thread_group_t *group) {
    thread_group_t *init_grp = init_task->group;

    bool wake_zombie_reaper = false;
    while (group->children) {
        thread_group_t *child = group->children;
        group->children       = child->next;
        if (group->children) group->children->prev = NULL;

        child->parent = init_grp;
        child->next   = init_grp->children;
        if (init_grp->children) init_grp->children->prev = child;
        init_grp->children = child;

        if (child->live_threads == 0) wake_zombie_reaper = true;
    }
    if (wake_zombie_reaper) wq_signal(&init_grp->child_wq, , true);
}

void task_drain(task_t *task) {
    mm_t *mm = task->mm;
    task->mm = NULL;
    if (mm) mm_unref(mm);

    task_handles_unref(task->handles);
    task_shm_unref(task->shm);
    task_fs_unref(task->fs);

    free_kstack((uint64_t)task->kstack_top);

    lock_tasklist();

    thread_group_t *parent = task->group->parent;

    if (task->next_thread) task->next_thread->prev_thread = task->prev_thread;
    if (task->prev_thread) task->prev_thread->next_thread = task->next_thread;
    if (task == task->group->threads) task->group->threads = task->next_thread;

    bool last = (--task->group->live_threads == 0);
    if (last) reparent_children_nolock(task->group); // before the parent can reap
    unlock_tasklist();

    fsa_free(&_task_fsa, task);
    if (last) wq_signal(&parent->child_wq, , true);
}

// Call under tasklist lock
static bool task_claim_exit(task_t *t) {
    if (t->exiting) return false;
    t->exiting = true;
    return true;
}

void task_exit(task_t *task, int status) {
    lock_tasklist();
    bool mine = task_claim_exit(task);
    if (task->group->tgid == task->tid && !task->group->group_exiting) task->group->exit_status = status;
    unlock_tasklist();
    if (mine) kill_task(task);
}

void task_exit_group(task_t *task, int status) {
    lock_tasklist();
    if (task->group->group_exiting) {
        unlock_tasklist();
        return;
    }
    task->group->group_exiting = true;
    task->group->exit_status   = status;
    unlock_tasklist();

    for (;;) {
        lock_tasklist();
        task_t *t = task->group->threads;
        while (t && (t == task || t->exiting)) t = t->next_thread;
        if (t) task_claim_exit(t);
        unlock_tasklist();

        if (!t) break;
        kill_task(t);
    }

    lock_tasklist();
    bool mine = task_claim_exit(task);
    unlock_tasklist();
    if (mine) kill_task(task);
}

static void group_reap_finish(thread_group_t *group) {
    lock_tasklist();

    if (group->next) group->next->prev = group->prev;
    if (group->prev) group->prev->next = group->next;
    if (group == group->parent->children) group->parent->children = group->next;

    rbtree_remove(&tgid_tree, &group->rbnode);
    unlock_tasklist();

    fsa_free(&_group_fsa, group);
}

int waitpid(task_t *task, pid_t pid) {
    lock_tasklist();
    thread_group_t *g = task->group->children;
    while (g && g->tgid != pid) g = g->next;

    if (!g || g->being_reaped) {
        unlock_tasklist();
        return -ECHILD;
    }
    g->being_reaped = true;

    int err;
    wq_wait_event_update_killable(&task->group->child_wq, g->live_threads == 0, unlock_tasklist(), , err);
    if (err) {
        lock_tasklist();
        g->being_reaped = false;
        unlock_tasklist();
        return err;
    }

    int res = g->exit_status;
    group_reap_finish(g);
    return res;
}

void *linker_elf_buf   = NULL;
size_t linker_elf_size = 0;

static void load_linker() {
    vfs_handle_t *ld_handle = NULL;
    int res                 = vfs_openat(NULL, "/lib/ld.so", SYSCALL_OPEN_FLAG_READ, 0, 0, &ld_handle);
    ssize_t linker_read_bytes;
    if (res == 0) {
        kout(KERNEL_INFO, "Loading ld.so...\n\n");
        uint64_t file_size = ld_handle->backing_node->stat.size;

        linker_elf_buf = kmalloc_heap(file_size);
        if (!linker_elf_buf) {
            panic("OOM error allocating memory for elf buffer\n");
        }
        linker_elf_size = file_size;

        linker_read_bytes = vfs_read(ld_handle, linker_elf_buf, file_size);
        vfs_close(ld_handle);
        if (linker_read_bytes < 0) {
            panic("Error reading /lib/ld.so: %d\n", (int)linker_read_bytes);
        } else if ((uint64_t)linker_read_bytes != file_size) {
            panic("Short read reading /lib/ld.so: expected %p, got %p\n", (void *)file_size, (void *)linker_read_bytes);
        }
    } else {
        panic("Error opening /lib/ld.so: %d\n", res);
    }
}

static void stack_push_qword(uint64_t qword, uint64_t **rsp) {
    *rsp  = (uint64_t *)((uint8_t *)(*rsp) - sizeof(uint64_t));
    **rsp = qword;
}

extern void user_task_hook(void);

#define EXEC_ALIGN8(x) (((x) + 7ULL) & ~7ULL)

// Total bytes the arguments take on the (single-page) initial user stack, or 0 if they're invalid/don't fit.
static size_t exec_args_stack_size(int argc, char *const *argv, int envc, char *const *envp) {
    size_t strings = 0;

    for (int i = 0; i < argc; i++) {
        if (!argv[i]) return 0;
        strings += EXEC_ALIGN8(strlen(argv[i]) + 1);
    }
    for (int i = 0; i < envc; i++) {
        if (!envp[i]) return 0;
        strings += EXEC_ALIGN8(strlen(envp[i]) + 1);
    }

    size_t qwords = 1 + (size_t)(argc + 1) + (size_t)(envc + 1);
    qwords        = (qwords + 1) & ~1ULL; // keep the final rsp 16-byte aligned

    return strings + qwords * sizeof(uint64_t) + 16;
}

int execute(const char *path, task_t *task, int argc, char *const *argv, int envc, char *const *envp,
            registers_t *regs) {
    if (!task || !path) {
        return -EINVAL;
    }

    // If we are replacing the current task, we need regs in order to ensure it returns to the correct place
    bool is_self = (task == current[get_curr_core()]);
    if (is_self && !regs) {
        return -EINVAL;
    }

    char *const default_argv[1] = { (char *)path };
    if (argc <= 0 || !argv) {
        argc = 1;
        argv = default_argv;
    }
    if (envc <= 0 || !envp) {
        envc = 0;
        envp = NULL;
    }

    // Everything is placed in the top page of the user stack; check that it fits before we touch the task
    size_t args_size = exec_args_stack_size(argc, argv, envc, envp);
    if (!args_size) {
        return -EINVAL;
    }
    if (args_size > PAGE_LEN - 64) {
        return -E2BIG;
    }

    // NOTE: this is ONLY for the vfs_open() call
    char *path_abs = kmalloc_heap(PATH_MAX);
    if (!path_abs) {
        printf("OOM Error: execute(): OOM error allocating memory for absolute path buffer\n");
        return -ENOMEM;
    }

    int res = handle_relative_path(path, task, path_abs);
    if (res < 0) {
        printf("execute(): failed to handle relative path %s for task %s (tid %p), errno %d\n", path, task->name,
               task->tid, res);
        kfree_heap(path_abs);
        return res;
    }

    if (strlen(path) > EXEC_MAX_PATH) {
        kfree_heap(path_abs);
        return -EINVAL;
    }

    if (!linker_elf_buf) {
        load_linker();
    }

    vfs_handle_t *ld_handle = NULL;

    res = vfs_openat(NULL, path_abs, SYSCALL_OPEN_FLAG_EX, 0, task->uid, &ld_handle);
    kfree_heap(path_abs);
    if (res != 0) {
        return res;
    }

    if (!S_ISREG(ld_handle->backing_node->stat.mode)) {
        vfs_close(ld_handle);
        return -EACCES;
    }

    // User only needs execute perms, but kernel still needs to be able to read it
    ld_handle->access |= ACCESS_READ;

    uint64_t file_size = ld_handle->backing_node->stat.size;
    if (file_size < sizeof(ELF_header_t) || file_size > EXEC_MAX_FILE_SIZE) {
        vfs_close(ld_handle);
        return -ENOEXEC;
    }

    void *elf_buf = kmalloc_heap(file_size);
    if (!elf_buf) {
        vfs_close(ld_handle);
        return -ENOMEM;
    }

    ssize_t read_bytes = vfs_read(ld_handle, elf_buf, file_size);
    vfs_close(ld_handle);
    if (read_bytes < 0) {
        kfree_heap(elf_buf);
        return (int)read_bytes;
    } else if ((uint64_t)read_bytes != file_size) {
        kfree_heap(elf_buf);
        return -EIO;
    }

    // Build the new image in a separate mm; the task isn't touched until nothing else can fail
    mm_t *new_mm = mm_new();
    if (!new_mm) {
        kout(KERNEL_WARN, "execute(): OOM: couldn't allocate new mm!\n");
        kfree_heap(elf_buf);
        return -ENOMEM;
    }

    // Load the linker first
    uint64_t linker_entry;
    res = loadelf(linker_elf_buf, linker_elf_size, new_mm, &linker_entry, LINKER_OFFS);
    if (res) {
        kfree_heap(elf_buf);
        mm_unref(new_mm);
        return res;
    }

    uint64_t entry;
    res = loadelf(elf_buf, file_size, new_mm, &entry, 0x400000ULL);
    kfree_heap(elf_buf);
    if (res) {
        mm_unref(new_mm);
        return res;
    }

    // TODO: user stack (must find an open address for it as well, because multiple tasks may share a page table)
    // TODO: use an actual address for this??
    vm_area_t *user_stack = NULL;
    if ((res = vmalloc((void *)(0x0000800000000000UL - 0x100000), 0x100000, VMA_USER | VMA_RW | VMALLOC_ZERO,
                       &user_stack, new_mm))) {
        kout(KERNEL_WARN, "execute(): couldn't alloc user stack (res %d)!\n", res);
        mm_unref(new_mm);
        return res;
    }
    uint64_t ustack_top = (uint64_t)user_stack->end;

    // Initial user stack, SysV-style (what crt0/ld.so expect), lowest address first:
    //   argc | argv[0..argc-1] | NULL | envp[0..envc-1] | NULL | (pad) | ...strings...
    // The strings sit at the top of the stack; the pointer array sits directly below them.
    // The whole block is built in a temporary kernel buffer, then copied to the user stack in one go.
    size_t strings_len = 0;
    for (int i = 0; i < argc; i++) strings_len += EXEC_ALIGN8(strlen(argv[i]) + 1);
    for (int i = 0; i < envc; i++) strings_len += EXEC_ALIGN8(strlen(envp[i]) + 1);

    size_t qwords = 1 + (size_t)(argc + 1) + (size_t)(envc + 1);
    qwords        = (qwords + 1) & ~1ULL; // even, so rsp is 16-byte aligned

    uint64_t user_strings_base = (ustack_top - strings_len) & ~0xFULL;
    uint64_t user_rsp          = user_strings_base - qwords * sizeof(uint64_t);
    size_t block_len           = (size_t)(ustack_top - user_rsp);

    uint8_t *block = kmalloc_heap(block_len);
    if (!block) {
        mm_unref(new_mm);
        return -ENOMEM;
    }
    memset(block, 0, block_len); // also provides the NULL terminators and padding

    // Offset into block of a user address
#define EXEC_BLOCK_OFFS(uaddr) ((size_t)((uaddr) - user_rsp))

    uint64_t *sp = (uint64_t *)block;
    sp[0]        = (uint64_t)argc;

    uint64_t ucursor = user_strings_base;
    for (int i = 0; i < argc; i++) {
        size_t len = strlen(argv[i]) + 1;
        memcpy(block + EXEC_BLOCK_OFFS(ucursor), argv[i], len);
        sp[1 + i]  = ucursor;
        ucursor   += EXEC_ALIGN8(len);
    }
    // sp[1 + argc] is the argv NULL terminator
    for (int i = 0; i < envc; i++) {
        size_t len = strlen(envp[i]) + 1;
        memcpy(block + EXEC_BLOCK_OFFS(ucursor), envp[i], len);
        sp[2 + argc + i]  = ucursor;
        ucursor          += EXEC_ALIGN8(len);
    }
    // sp[2 + argc + envc] is the envp NULL terminator
#undef EXEC_BLOCK_OFFS

    res = copy_to_user_buf((void *)user_rsp, block, block_len, false, new_mm);
    kfree_heap(block);
    if (res) {
        mm_unref(new_mm);
        return res < 0 ? res : -EFAULT;
    }

    // Nothing can fail from here on, so switch the task over to the new image
    bool irq        = irq_save();
    mm_t *old_mm    = task->mm;
    task->mm        = new_mm; // Takes over the reference from mm_new()
    task->mm_to_use = new_mm;
    if (is_self) switch_mm(new_mm);
    irq_restore(irq);

    if (old_mm) mm_unref(old_mm);

    if (is_self) {
        // We are running on this task's kernel stack and it is already scheduled, so only change where we return to
        memset(regs, 0, sizeof(registers_t));
        regs->iret_ss     = USER_DS | 3;
        regs->iret_rsp    = user_rsp;
        regs->iret_rflags = DEFAULT_FLAGS;
        regs->iret_cs     = USER_CS | 3;
        regs->iret_rip    = linker_entry;
        regs->rdi         = user_rsp;
        regs->rsi         = LINKER_OFFS;
        regs->rdx         = 0x400000ULL; // binary base addr
        return 0;
    }

    task->thread_state.ds = USER_DS | 3;
    task->thread_state.es = USER_DS | 3;
    task->thread_state.fs = USER_DS | 3;
    task->thread_state.gs = USER_DS | 3;

    task->thread_state.rsp = (uint64_t)task->kstack_top;

    stack_push_qword((uint64_t)USER_DS | 3, (uint64_t **)&task->thread_state.rsp);   // SS
    stack_push_qword(user_rsp, (uint64_t **)&task->thread_state.rsp);                // RSP
    stack_push_qword((uint64_t)DEFAULT_FLAGS, (uint64_t **)&task->thread_state.rsp); // RFLAGS
    stack_push_qword((uint64_t)USER_CS | 3, (uint64_t **)&task->thread_state.rsp);   // CS
    stack_push_qword((uint64_t)linker_entry, (uint64_t **)&task->thread_state.rsp);  // RIP

    stack_push_qword(user_rsp, (uint64_t **)&task->thread_state.rsp);              // for rdi
    stack_push_qword((uint64_t)LINKER_OFFS, (uint64_t **)&task->thread_state.rsp); // for rsi; linker base addr
    stack_push_qword((uint64_t)0x400000ULL, (uint64_t **)&task->thread_state.rsp); // for rdx; shell binary base addr

    stack_push_qword((uint64_t)user_task_hook, (uint64_t **)&task->thread_state.rsp);

    // Push the kernel stack now
    stack_push_qword(0, (uint64_t **)&task->thread_state.rsp); // rbp
    stack_push_qword(0, (uint64_t **)&task->thread_state.rsp); // rbx
    stack_push_qword(0, (uint64_t **)&task->thread_state.rsp); // r12
    stack_push_qword(0, (uint64_t **)&task->thread_state.rsp); // r13
    stack_push_qword(0, (uint64_t **)&task->thread_state.rsp); // r14
    stack_push_qword(0, (uint64_t **)&task->thread_state.rsp); // r15

    bool _i = irq_save();
    lock_rq();
    task_ready(task);
    unlock_rq();
    irq_restore(_i);

    return 0;
}

extern void fork_child_hook(void);

void task_fork(task_t *task, registers_t *regs) {
    // Independent mm, files, etc.

    mm_t *new_mm                = mm_clone(task->mm);
    task_handles_t *new_handles = task_handles_clone(task->handles);
    task_shm_t *new_shm         = task_shm_new();
    task_fs_t *new_fs           = task_fs_clone(task->fs);
    thread_group_t *new_group   = thread_group_new(task->group, false);

    if (!new_mm || !new_handles || !new_shm || !new_fs || !new_group) {
        if (new_mm) mm_unref(new_mm);
        if (new_handles) task_handles_unref(new_handles);
        if (new_shm) task_shm_unref(new_shm);
        if (new_fs) task_fs_unref(new_fs);
        if (new_group) group_reap_finish(new_group);

        regs->rax = -ENOMEM;
        return;
    }

    task_t *new_task = create_task(task->name, new_mm, new_handles, new_shm, new_fs, new_group, true);
    if (!new_task) {
        mm_unref(new_mm);
        task_handles_unref(new_handles);
        task_shm_unref(new_shm);
        task_fs_unref(new_fs);
        group_reap_finish(new_group);

        regs->rax = -ENOMEM;
        return;
    }

    // Point to the bottom of the regs struct in the stack; equivalent to (uint64_t)kstack_top - sizeof(registers_t)
    registers_t *child_regs = (registers_t *)new_task->kstack_top - 1;
    *child_regs             = *regs;
    child_regs->rax         = 0; // fork() returns 0 to the child

    uint64_t *sp = (uint64_t *)child_regs;
    *--sp        = (uint64_t)fork_child_hook; // kcontext_resume returns here
    for (int i = 0; i < 6; i++) *--sp = 0;    // rbp, rbx, r12-r15
    new_task->thread_state.rsp = (uint64_t)sp;

    task_ready_safe(new_task);

    regs->rax = new_task->tid;
    return;
}