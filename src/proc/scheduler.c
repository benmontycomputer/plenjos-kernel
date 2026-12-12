#include "proc/scheduler.h"

#include "arch/x86_64/apic/apic.h"
#include "arch/x86_64/apic/ioapic.h"
#include "arch/x86_64/common.h"
#include "arch/x86_64/gdt/tss.h"
#include "arch/x86_64/irq.h"
#include "cpu/cpu.h"
#include "lib/special_mem/fixed_size_allocator.h"
#include "lib/stdio.h"
#include "mm/mm.h"
#include "proc/task.h"
#include "syscall/syscall.h"
#include "timer/pit.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#define MAX_KERNEL_TASKS 8192

/**
 * Note: many of these functions should not be called with interrupts enabled.
 */

task_t *current[MAX_CORES];

static task_t ktask = { 0 };

#define WORKERS 16

static fixed_size_allocator_t _work_fsa = FSA_DEFAULT(sizeof(struct work));
static wait_queue_t work_wq             = WQ_INIT;
static struct work *work_queue          = NULL; // Protected by work_wq lock
static task_t *worker_threads[WORKERS];
static task_handles_t worker_handles = { 0 };
static task_shm_t worker_shm         = { 0 };
static task_fs_t worker_fs           = { 0 };

static task_t *rq = NULL;

static mutex current_lock = MUTEX_INIT;
static mutex rq_lock      = MUTEX_INIT;

// Set by kill_task() for a remote core that is still running; cleared once the core leaves it
static _Atomic bool kill_pending[MAX_CORES];

// Primarily to stop excess cr3 writes
static mm_t *loaded_mm[MAX_CORES];

static uint64_t volatile scheduler_ticks;

// How long kill_task() waits for a remote core to acknowledge before giving up and warning
#define KILL_ACK_SPIN_LIMIT 200000000ULL

extern void kcontext_block(uint64_t *saved_rsp, mutex *m);

__attribute__((noreturn)) //
extern void kcontext_resume(uint64_t saved_rsp);

static void lock_current() {
    mutex_lock(&current_lock);
}

static void unlock_current() {
    mutex_unlock(&current_lock);
}

void lock_rq() {
    mutex_lock(&rq_lock);
}

void unlock_rq() {
    mutex_unlock(&rq_lock);
}

static task_t *rq_pop() {
    if (!rq) {
        return NULL;
    }

    task_t *res = rq;

    rq          = rq->q_next;
    res->q_next = NULL;

    return res;
}

static task_t *rq_remove(task_t *task) {
    if (!rq) {
        return NULL;
    }

    task_t **link = &rq;

    while (*link && *link != task) {
        link = &((*link)->q_next);
    }

    if (*link) {
        *link = (*link)->q_next;

        task->q_next = NULL;

        return task;
    } else {
        // Shouldn't happen
        return NULL;
    }
}

static void rq_add(task_t *task) {
    task->q_next = NULL;

    task_t **link = &rq;

    while (*link) {
        link = &((*link)->q_next);
    }

    *link = task;
}

// Cores hold references to stop mm's from being freed by an mm_unref() until they are completely done
void switch_mm(mm_t *mm) {
    uint32_t curr_core = get_curr_core();
    mm_t *old          = loaded_mm[curr_core];

    if (old == mm) return;

    // kernel_mm is never freed, so it isn't counted
    if (mm != kernel_mm) mm_ref(mm);
    loaded_mm[curr_core] = mm;
    set_cr3_addr(mm->cr3);

    if (old && old != kernel_mm) mm_unref(old);
}

__attribute__((noreturn)) //
static void worker_thread() {
    asm volatile("sti");
    for (;;) {
        struct work *w;
        wq_wait_event_update(
            &work_wq, work_queue != NULL, , do {
                w          = work_queue;
                work_queue = work_queue->next;
            } while (0));

        bool embedded = w->embedded;
        w->func(w->data);

        bool _i = irq_save();
        if (!embedded) fsa_free(&_work_fsa, w);
        irq_restore(_i);
    }
}

int request_work(work_func_t func, void *arg) {
    bool _i        = irq_save();
    struct work *w = fsa_alloc(&_work_fsa);
    irq_restore(_i);

    if (!w) {
        return -ENOMEM;
    }

    w->func = func;
    w->data = arg;
    w->next = NULL;

    wq_signal(
        &work_wq,
        do {
            struct work **slot = &work_queue;
            while (*slot) slot = &(*slot)->next;
            *slot = w;
        } while (0),
        false);

    return 0;
}

void request_work_static(struct work *w, work_func_t func, void *arg) {
    w->func = func;
    w->data = arg;
    w->next = NULL;

    wq_signal(
        &work_wq,
        do {
            struct work **slot = &work_queue;
            while (*slot) slot = &(*slot)->next;
            *slot = w;
        } while (0),
        false);
}

// NOTE: caller must still call cpu_scheduler_task() if killing the current task; this function does not IPI the current
// core as the IPI would be received later on and interrupt something else. If the task is running on another core, this
// waits for that core to leave it, so don't call this while holding any locks.
void kill_task(task_t *task) {
    bool _i            = irq_save();
    uint32_t curr_core = get_curr_core();
    uint32_t target    = MAX_CORES; // None

    if (task->tid <= 1) {
        kout(KERNEL_PANIC, "\n\n[ FATAL ERROR: kill_task called on tid %d! ]\n", (int)task->tid);
    }

    lock_current();

    lock_rq();
    if (task->state == READY) {
        rq_remove(task);
    }
    task->state = DEAD;
    unlock_rq();

    uint32_t i;
    for (i = 0; i < get_n_cores(); i++) {
        if (current[i] == task) {
            if (i != curr_core) {
                target = i;
                atomic_store_explicit(&kill_pending[i], true, __ATOMIC_RELEASE);
                send_ipi((uint8_t)cpu_cores[i].lapic_id, IPI_KILL_IRQ + 32);
            }
            break;
        }
    }

    unlock_current();

    if (i == get_n_cores()) {
        // Didn't find in current
        task->drain_work.embedded = 1;
        request_work_static(&task->drain_work, (work_func_t)task_drain, task);
    }
    irq_restore(_i);

    if (target == MAX_CORES) {
        // Either not in current or running on current core
        return;
    }

    uint64_t spins = 0;
    while (atomic_load_explicit(&kill_pending[target], __ATOMIC_ACQUIRE)) {
        if (++spins == KILL_ACK_SPIN_LIMIT) {
            kout(KERNEL_WARN, "kill_task(): core %d didn't acknowledge killing task %d\n", (int)target, (int)task->tid);
            break;
        }
        asm volatile("pause");
    }
}

// NOTE: this just forces a schedule call; it does NOT update thread state
// It only does anything if kill_task() flagged this core; otherwise it keeps running
void ipi_kill_routine(registers_t *regs, void *data) {
    // TODO: is this all correct?
    apic_send_eoi();
    uint32_t curr_core = get_curr_core();

    if (!cpu_cores[curr_core].online) {
        asm volatile("cli");
        hcf();
    }

    if (!atomic_load_explicit(&kill_pending[curr_core], __ATOMIC_ACQUIRE)) {
        return;
    }

    // Kernel code may hold locks so don't kill it; it'll remain flagged and thus won't go back to user mode.
    if ((regs->iret_cs & 3) == 0) {
        return;
    }

    kout(KERNEL_INFO, "Received kill IPI on core %d, switching to another thread...\n", curr_core);

    // cpu_scheduler_task_c() resets this core's GS base and acknowledges the kill.
    cpu_scheduler_task();
}

// TODO: differentiate between wakeup and preempt? or change wakeup to preempt?
// TODO: rename this to yield
void ipi_wakeup_routine(registers_t *regs, void *data) {
    apic_send_eoi();

    uint32_t curr_core = get_curr_core();

    lock_current();

    // Check again w/ lock acquired
    if (current[curr_core] == &ktask) {
        unlock_current();
        return;
    }

    if (current[curr_core]) {
        // Don't preempt kernel code
        // TODO: get rid of this
        /* if ((regs->iret_cs & 3) == 0) {
            unlock_current();
            return;
        } */

        task_t *task       = current[curr_core];
        current[curr_core] = NULL;
        unlock_current();

        lock_rq();
        if (task->state == RUNNING) {
            task->state = READY;
            rq_add(task);
        }
        kcontext_block(&task->thread_state.rsp, &rq_lock);
    } else {
        unlock_current();

        cpu_scheduler_task();
    }
}

void syscall_dispatch(registers_t *regs) {
    uint32_t curr_core = get_curr_core();

    lock_current();

    task_t *task = current[curr_core];
    if (!task || task == &ktask) {
        for (uint32_t i = 0; i < get_n_cores(); i++) {
            printf("core %d: task=%p tid=%d state=%d\n", i, current[i], current[i] ? (int)current[i]->tid : -1,
                   current[i] ? (int)current[i]->state : -1);
        }
        panic("syscall_dispatch() core %u (lapic %u) no thread; rax=%lu rip=%p rsp=%p\n", curr_core,
              get_curr_lapic_id() /* or your lapic id read */, regs->rax, regs->iret_rip, regs->iret_rsp);
    }

    unlock_current();

    asm volatile("sti");
    syscall(regs, task);
    asm volatile("cli");

    // Make sure we survived the syscall before returning to user mode
    if (task->state == DEAD) {
        cpu_scheduler_task();
    }
}

// TODO: more efficient way to wakeup than just sending to all cores
static void send_wakeup_ipi() {
    uint32_t curr_core = get_curr_core();

    for (size_t i = 0; i < get_n_cores(); i++) {
        if (cpu_cores[i].online && i != curr_core) {
            // There's a core without a thread assigned, wake it up
            // printf("Waking up core %d\n", i);
            send_ipi(cpu_cores[i].lapic_id, IPI_WAKEUP_IRQ + 32); // IPI for wakeup
        }
    }
}

void task_ready(task_t *task) {
    if (task->state == READY || task->state == RUNNING) {
        panic("task_ready() called on task %u which was already %s\n", task->tid,
              task->state == RUNNING ? "running" : "ready");
    }
    task->state = READY;
    rq_add(task);

    // TODO: should this be part of scheduler tick or something?
    send_wakeup_ipi();
}

void task_ready_safe(task_t *task) {
    bool _i = irq_save();
    lock_rq();
    task_ready(task);
    unlock_rq();
    irq_restore(_i);
}

void populate_ktask(mm_t *mm) {
    ktask.mm        = NULL;
    ktask.mm_to_use = mm;
    current[0]      = &ktask;
}

void start_scheduler() {
    cpu_cores[0].online = true;

    for (int i = 0; i < WORKERS; i++) {
        thread_group_t *group = thread_group_new(NULL, true);
        task_t *task          = create_task("kernel_task", kernel_mm, &worker_handles, &worker_shm, &worker_fs, group, true);
        if (!task) {
            panic("start_scheduler(): couldn't create worker!\n");
        }

        worker_threads[i] = task;

        uint64_t *sp = (uint64_t *)task->kstack_top;
        *--sp        = (uint64_t)0;
        *--sp        = (uint64_t)worker_thread; // kcontext_resume returns here
        for (int i = 0; i < 6; i++) *--sp = 0;  // rbp, rbx, r12-r15
        task->thread_state.rsp = (uint64_t)sp;

        task_ready_safe(task);
    }
}

void stop_scheduler() {
    for (uint32_t i = 0; i < get_n_cores(); i++) {
        cpu_cores[i].online = false;
        send_ipi(cpu_cores[i].lapic_id, IPI_KILL_IRQ + 32);
    }
}

// Marks the task as blocked and waits for it to be woken, only releasing the mutex at the last second and reacquiring
// it upon wake
void block(wait_queue_t *wq, task_t *task) {
    bool irq = irq_save();
    lock_current();
    // A task killed by another core must stay DEAD, or it could be woken and run again
    if (task->state != DEAD) task->state = BLOCKED;
    task->blocked_by         = wq;
    current[get_curr_core()] = NULL;
    unlock_current();

    kcontext_block(&task->thread_state.rsp, &wq->lock);

    mutex_lock(&wq->lock);
    irq_restore(irq);
}

__attribute__((noreturn)) //
void cpu_scheduler_task_c(uint32_t curr_core) {
    // Clear the core's current process and tell kill_task() that this core has left the old thread. Doing both under
    // the lock means kill_task() can't flag this core for the old thread afterwards and hit whatever runs next.
    lock_current();
    task_t *old = current[curr_core];
    current[curr_core] = NULL;
    atomic_store_explicit(&kill_pending[curr_core], false, __ATOMIC_RELEASE);
    unlock_current();
    if (old && old->state == DEAD) {
        old->drain_work.embedded = 1;
        request_work_static(&old->drain_work, (work_func_t)task_drain, old);
    }

    if (!cpu_cores[curr_core].online) {
        hcf();
    }

    // Pick the thread and mark it RUNNING under the lock, and keep using the local copy afterwards. Otherwise a
    // concurrent kill_task() could mark it DEAD between the pop and our write, and we would overwrite DEAD with
    // RUNNING and resume a thread that is being freed.
    lock_current();
    lock_rq();
    task_t *task       = rq_pop();
    current[curr_core] = task;
    if (task) {
        task->state = RUNNING;
    }
    unlock_rq();
    unlock_current();

    if (task) {
        // For syscalls
        cpu_cores[curr_core].kernel_gs_base->syscall_stack = (uint64_t)task->kstack_top;
        // For interrupts/exceptions taken from user mode
        tss_obj[curr_core].rsp0                            = (uint64_t)task->kstack_top;

        switch_mm(task->mm_to_use);

        kcontext_resume(task->thread_state.rsp);
    }

    for (;;) {
        asm volatile("sti");
        asm volatile("hlt");
        asm volatile("cli");
        if (rq) {
            cpu_scheduler_task();
        }
    }
}