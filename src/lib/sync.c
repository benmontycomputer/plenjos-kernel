#include "sync.h"

#include "arch/x86_64/common.h"
#include "lib/stdio.h"
#include "proc/scheduler.h"

void wait_for_completion(completion_t *c) {
    wq_wait_event_update(
        &c->wq, c->cnt != 0,
        do {
            if (c->wq.waiting) {
                panic("wait_for_completion(): multiple waiters!\n");
            }
        } while (0),
        c->cnt--);
}

void complete(completion_t *c) {
    wq_signal(&c->wq, c->cnt++, false);
}

void wq_wake_locked(wait_queue_t *wq, bool all) {
    while (wq->waiting) {
        task_t *t   = wq->waiting;
        wq->waiting = t->q_next;
        t->q_next   = NULL;

        // Skip tasks killed while waiting; check state under the rq lock so kill_task() can't race us
        lock_rq();
        bool wake = t->state == BLOCKED;
        if (wake) task_ready(t);
        unlock_rq();

        if (wake && !all) break;
    }
}

void wq_wake_one(wait_queue_t *wq) {
    bool _i = irq_save();
    mutex_lock(&wq->lock);
    wq_wake_locked(wq, false);
    mutex_unlock(&wq->lock);
    irq_restore(_i);
}

void wq_wake_all(wait_queue_t *wq) {
    bool _i = irq_save();
    mutex_lock(&wq->lock);
    wq_wake_locked(wq, true);
    mutex_unlock(&wq->lock);
    irq_restore(_i);
}

void wq_sleep_locked(wait_queue_t *wq) {
    task_t *task = current[get_curr_core()];
    if (!task) panic("wait_for_completion() called in non-thread context!\n");

    task->q_next = NULL;

    task_t **waiting = &wq->waiting;
    while (*waiting) waiting = &(*waiting)->q_next;
    *waiting = task;

    block(wq, task);
}

void wq_sleep_killable_locked(wait_queue_t *wq) {
    task_t *task = current[get_curr_core()];
    if (!task) panic("wq_sleep_killable_locked() called in non-thread context!\n");

    task->killable_wait = true;
    wq_sleep_locked(wq);
    task->killable_wait = false;
}

bool current_task_dying(void) {
    task_t *task = current[get_curr_core()];
    return task && atomic_load_explicit(&task->dying, __ATOMIC_ACQUIRE);
}

void excl_lock_acquire(excl_lock_t *lock) {
    bool _i = irq_save();
    mutex_lock(&lock->wq.lock);
    while (lock->held) wq_sleep_locked(&lock->wq);
    lock->held = true;
    mutex_unlock(&lock->wq.lock);
    irq_restore(_i);
}

void excl_lock_release(excl_lock_t *lock) {
    bool _i = irq_save();
    mutex_lock(&lock->wq.lock);
    lock->held = false;
    wq_wake_locked(&lock->wq, false);
    mutex_unlock(&lock->wq.lock);
    irq_restore(_i);
}

void rwsem_acquire_read(rwsem_t *rwsem) {
    wq_wait_event_update(&rwsem->wq, !(rwsem->writer || rwsem->writers_waiting > 0), , rwsem->readers++);
}

void rwsem_release_read(rwsem_t *rwsem) {
    wq_signal_if_0(&rwsem->wq, --rwsem->readers, false);
}

void rwsem_acquire_write(rwsem_t *rwsem) {
    wq_wait_event_update(
        &rwsem->wq, !(rwsem->writer || rwsem->readers > 0), rwsem->writers_waiting++, do {
            rwsem->writers_waiting--;
            rwsem->writer = true;
        } while (0));
}

void rwsem_release_write(rwsem_t *rwsem) {
    wq_signal(&rwsem->wq, rwsem->writer = false, true);
}