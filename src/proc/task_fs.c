#include "lib/special_mem/fixed_size_allocator.h"
#include "lib/stdio.h"
#include "lib/string.h"
#include "task.h"

static fixed_size_allocator_t _task_fs_fsa = FSA_DEFAULT(sizeof(task_fs_t));

task_fs_t *task_fs_new() {
    return task_fs_clone(&(task_fs_t) { .cwd = "/" });
}

task_fs_t *task_fs_clone(task_fs_t *old) {
    task_fs_t *new = fsa_alloc(&_task_fs_fsa);
    if (!new) {
        kout(KERNEL_WARN, "OOM: task_fs_clone(): fsa_alloc() failed!\n");
        return NULL;
    }

    physptr_t cwd_frame = find_next_free_frame();
    if (!cwd_frame) {
        kout(KERNEL_WARN, "OOM: task_fs_clone(): error allocating memory for task_fs cwd (OOM?).\n");
        fsa_free(&_task_fs_fsa, new);
        return NULL;
    }
    char *cwd = phys_to_virt(cwd_frame);
    memset(cwd, 0, PAGE_LEN);
    new->cwd = cwd;
    strncpy(cwd, old->cwd, PATH_MAX);
    cwd[PATH_MAX - 1] = '\0';

    new->lock    = (rwsem_t)RWSEM_INIT;
    new->ref_cnt = 1;

    return new;
}

int task_fs_ref(task_fs_t *task_fs) {
    return atomic_fetch_add(&task_fs->ref_cnt, 1);
}

int task_fs_unref(task_fs_t *task_fs) {
    int prev = atomic_fetch_sub(&task_fs->ref_cnt, 1);

    if (prev == 1) {
        // Free
        phys_mem_unref_frame(virt_to_frame(task_fs->cwd));
        fsa_free(&_task_fs_fsa, task_fs);
    }

    return prev;
}