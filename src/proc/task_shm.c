#include "lib/special_mem/fixed_size_allocator.h"
#include "shm.h"
#include "task.h"
#include "lib/stdio.h"

static fixed_size_allocator_t _task_shm_fsa = FSA_DEFAULT(sizeof(task_shm_t));

int task_shm_ref(task_shm_t *task_shm) {
    return atomic_fetch_add(&task_shm->ref_cnt, 1);
}

int task_shm_unref(task_shm_t *task_shm) {
    int prev = atomic_fetch_sub(&task_shm->ref_cnt, 1);

    if (prev == 1) {
        // Free
        struct shm *shm;
        while ((shm = task_shm->head)) {
            shm_owner_unref(shm);
        }
        fsa_free(&_task_shm_fsa, task_shm);
    }

    return prev;
}

void task_shm_add(task_shm_t *task_shm, struct shm *shm) {
    rwsem_acquire_write(&task_shm->lock);

    shm->next      = task_shm->head;
    task_shm->head = shm;

    rwsem_release_write(&task_shm->lock);
}

void task_shm_remove(task_shm_t *task_shm, struct shm *shm) {
    rwsem_acquire_write(&task_shm->lock);

    struct shm **link = &task_shm->head;
    while (*link) {
        if (*link == shm) {
            *link     = shm->next;
            shm->next = NULL;
            goto done;
        }
        link = &(*link)->next;
    }

    panic("task_shm_remove(): couldn't find shm!\n");

done:
    rwsem_release_write(&task_shm->lock);
}

task_shm_t *task_shm_new() {
    task_shm_t *res = fsa_alloc(&_task_shm_fsa);
    if (!res) {
        return NULL;
    }

    res->ref_cnt = 1;
    res->lock = (rwsem_t)RWSEM_INIT;
    return res;
}