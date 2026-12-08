#pragma once

#include "lib/sync.h"
#include "mm/mm.h"
#include "proc/task.h"

#include <stdbool.h>

typedef int shm_id_t;

// These are meant to be both inserted into a task's shm linked list and into the global shm tree.
struct shm {
    rbnode_t node;    // For shm tree
    struct shm *next; // For task's linked list

    pte_t *frames;

    shm_id_t id;

    size_t size;

    task_shm_t *owner;
    bool others_can_write;

    atomic_int ref_cnt;
    // This also corresponds to one of the refs in ref_cnt; it exists to prevent the owner from calling owner_unref on
    // it multiple times and removing others' refs from ref_cnt
    atomic_bool owner_ref;
    rwsem_t lock; // For paging/mapping only; doesn't protect anything else
};

struct shm *shm_alloc(size_t size, task_t *owner, bool others_can_write);

// Can be used by anyone with a mapping
void shm_ref(struct shm *shm);
void shm_unref(struct shm *shm);
void shm_owner_unref(struct shm *shm);

int syscall_routine_shm_alloc(size_t size, syscall_shm_flags_t flags, task_t *task);
void *syscall_routine_shm_map(shm_id_t id, void *hint, syscall_memmap_flags_t flags, task_t *task, mm_t *mm);
int syscall_routine_shm_unmap(ptr_t addr, task_t *task, mm_t *mm);
int syscall_routine_shm_free(shm_id_t id, task_t *task);

void shm_init();