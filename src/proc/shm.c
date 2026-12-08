#include "shm.h"

#include "lib/special_mem/fixed_size_allocator.h"
#include "lib/stdio.h"
#include "proc/task.h"

static rbtree_t _shm_tree              = { 0 };
static rwsem_t _shm_tree_lock          = RWSEM_INIT;
static fixed_size_allocator_t _shm_fsa = FSA_DEFAULT(sizeof(struct shm));

static int shm_cmp(const rbnode_t *a, const rbnode_t *b) {
    struct shm *sa = (struct shm *)a;
    struct shm *sb = (struct shm *)b;

    return (sa->id > sb->id) - (sa->id < sb->id);
}

// TOOD: IMPORTANT: SECURITY: randomize these and/or implement some sort of access control beyond others_can_write
static _Atomic(shm_id_t) next_id;
struct shm *shm_alloc(size_t size, task_t *owner, bool others_can_write) {
    if (!_shm_tree.cmp) {
        rbtree_init(&_shm_tree, shm_cmp);
    }

    struct shm *s = fsa_alloc(&_shm_fsa);
    if (!s) {
        kout(KERNEL_WARN, "OOM: shm_alloc(): fsa_alloc() failed!\n");
        return NULL;
    }

    s->size             = size;
    s->lock             = (rwsem_t)RWSEM_INIT;
    s->others_can_write = others_can_write;
    s->owner            = owner;
    s->ref_cnt          = 1;
    s->owner_ref        = true;

    s->id = atomic_fetch_add(&next_id, 1);

    rwsem_acquire_write(&_shm_tree_lock);

    int res = rbtree_insert(&_shm_tree, &s->node);
    if (res) {
        panic("shm_alloc(): rbtree_insert returned %d!\n", res);
    }

    rwsem_release_write(&_shm_tree_lock);

    return s;
}

void shm_unref(struct shm *shm) {
    if (!_shm_tree.cmp) {
        panic("shm_free() called before _shm_tree initialized!\n");
    }

    rwsem_acquire_write(&_shm_tree_lock);

    int old = atomic_fetch_sub(&shm->ref_cnt, 1);
    if (old < 1) {
        panic("shm_free(): old was %d!\n", old);
    } else if (old == 1 && !shm->owner_ref) {
        // No more references
        int res = rbtree_remove(&_shm_tree, &shm->node);
        if (res) {
            panic("shm_unref(): rbtree_remove() returned %d!\n", res);
        }
    }

    rwsem_release_write(&_shm_tree_lock);
}

void shm_owner_unref(struct shm *shm) {
    bool old = atomic_exchange(&shm->owner_ref, false);

    if (old) shm_unref(shm);
}

shm_id_t syscall_routine_shm_alloc(size_t size, syscall_shm_flags_t flags, task_t *task) {
    if (flags & ~SYSCALL_SHM_FLAG_READONLY_OTHERS) {
        return -EINVAL;
    }

    struct shm *s = shm_alloc(size, task, !(flags & SYSCALL_SHM_FLAG_READONLY_OTHERS));
    if (!s) {
        return -ENOMEM;
    }

    return s->id;
}

void *syscall_routine_shm_map(shm_id_t id, void *hint, syscall_memmap_flags_t flags, task_t *task, mm_t *mm) {
    if (id < 0) {
        return NULL;
    }

    return NULL;
}

int syscall_routine_shm_unmap(ptr_t addr, task_t *task, mm_t *mm);
int syscall_routine_shm_free(shm_id_t id, task_t *task);