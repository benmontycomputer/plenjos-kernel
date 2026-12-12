#pragma once

#include "cpu/cpu.h"
#include "proc/task.h"

extern task_t *current[MAX_CORES];
extern task_t *init_task;

bool is_ktask_placeholder(task_t *task);

void kill_task(task_t *task);

// Loads mm on this core. Interrupts must be disabled.
void switch_mm(mm_t *mm);

void ipi_kill_routine(registers_t *regs, void *data);
void ipi_wakeup_routine(registers_t *regs, void *data);

// These DO NOT acquire the lock; it must be done by the caller
void task_ready(task_t *task);

// This DOES acquire the lock, as well as disabling interrupts
void task_ready_safe(task_t *task);

void lock_rq(void);
void unlock_rq(void);

__attribute__((noreturn)) //
extern void cpu_scheduler_task(void);

// DO NOT call this! It should only be called from assembly.
void cpu_scheduler_task_c(uint32_t curr_core);

int request_work(work_func_t func, void *arg);

// Cannot fail
void request_work_static(struct work *w, work_func_t func, void *arg);

// Call before going to user mode; this exits the task if needed
void task_check_dying(task_t *task);

void populate_ktask(mm_t *mm);
void start_scheduler(void);
void stop_scheduler(void);

void block(wait_queue_t *wq, task_t *task);

void syscall_dispatch(registers_t *regs);