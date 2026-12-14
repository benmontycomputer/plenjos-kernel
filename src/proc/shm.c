#include "shm.h"

#include "lib/kmalloc.h"
#include "lib/special_mem/fixed_size_allocator.h"
#include "lib/stdio.h"
#include "proc/task.h"

#define SHM_MAX_SIZE (1ULL << 28) // 256 MiB; keeps kmalloc_heap() requirements under 64 KiB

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
    size = (size + PAGE_LEN - 1) & ~(uint64_t)0xFFF; // Round up

    if (size > SHM_MAX_SIZE) {
        return NULL;
    }

    struct shm *s = fsa_alloc(&_shm_fsa);
    if (!s) {
        kout(KERNEL_WARN, "OOM: shm_alloc(): fsa_alloc() failed!\n");
        return NULL;
    }

    pte_t *frames = kmalloc_heap((size / PAGE_LEN) * sizeof(*frames));
    if (!frames) {
        kout(KERNEL_WARN, "OOM: shm_alloc(): kmalloc_heap() failed!\n");
        fsa_free(&_shm_fsa, s);
        return NULL;
    }
    for (size_t i = 0; i < (size / PAGE_LEN); i++) {
        frames[i] = SWAP_FRAME_UNMAPPED;
    }

    s->size             = size;
    s->lock             = (rwsem_t)RWSEM_INIT;
    s->others_can_write = others_can_write;
    s->owner            = owner->shm;
    s->ref_cnt          = 1;
    s->owner_ref        = true;

    s->frames = frames;

    s->id = atomic_fetch_add(&next_id, 1);

    rwsem_acquire_write(&_shm_tree_lock);

    int res = rbtree_insert(&_shm_tree, &s->node);
    if (res) {
        panic("shm_alloc(): rbtree_insert returned %d!\n", res);
    }
    task_shm_add(owner->shm, s);

    rwsem_release_write(&_shm_tree_lock);

    return s;
}

static inline void shm_unref_nolock(struct shm *shm) {
    int old = atomic_fetch_sub(&shm->ref_cnt, 1);
    if (old < 1) {
        panic("shm_unref_nolock(): old was %d!\n", old);
    } else if (old == 1 && !shm->owner_ref) {
        // No more references
        int res = rbtree_remove(&_shm_tree, &shm->node);
        if (res) {
            panic("shm_unref_nolock(): rbtree_remove() returned %d!\n", res);
        }
        for (size_t i = 0; i < shm->size / PAGE_LEN; i++) {
            if (shm->frames[i] != 0 && shm->frames[i] != SWAP_FRAME_UNMAPPED) {
                // TODO: SWAP: free the swap frame
                phys_mem_unref_frame(pte_to_frame(shm->frames[i]));
            }
        }
        kfree_heap(shm->frames);
        fsa_free(&_shm_fsa, shm);
    }
}

void shm_ref(struct shm *shm) {
    atomic_fetch_add(&shm->ref_cnt, 1);
}

void shm_unref(struct shm *shm) {
    rwsem_acquire_write(&_shm_tree_lock);

    shm_unref_nolock(shm);

    rwsem_release_write(&_shm_tree_lock);
}

void shm_owner_unref(struct shm *shm) {
    bool old = atomic_exchange(&shm->owner_ref, false);
    if (old) {
        task_shm_remove(shm->owner, shm);
        shm->owner = NULL;
        shm_unref(shm);
    }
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

// TODO: write protect currently does nothing at the map and fault layers
void *syscall_routine_shm_map(shm_id_t id, void *hint, syscall_memmap_flags_t flags, task_t *task, mm_t *mm) {
    if (id < 0) {
        return NULL;
    }

    rwsem_acquire_read(&_shm_tree_lock);

    struct shm comp = { .id = id };
    struct shm *s   = (struct shm *)rbtree_find(&_shm_tree, &comp.node);

    if (!s || (!s->others_can_write && (flags & SYSCALL_MEMMAP_FLAG_WR) && task->shm != s->owner)) {
        rwsem_release_read(&_shm_tree_lock);
        return NULL;
    }

    vma_flags_t req_flags = VMA_USER | VMA_TYPE_SHM;
    if (flags & SYSCALL_MEMMAP_FLAG_WR) {
        req_flags |= VMA_RW;
    }
    if (flags & SYSCALL_MEMMAP_FLAG_FIXED) {
        req_flags |= VMALLOC_FIXED;
    }
    shm_ref(s);
    rwsem_release_read(&_shm_tree_lock);

    vm_area_t *vma;
    int res = vmmap_shm(s, hint, s->size, req_flags, &vma, mm);
    if (!res) {
        return (void *)vma->start;
    }
    shm_unref(s);
    return NULL;
}

int syscall_routine_shm_unmap(ptr_t addr, task_t *task, mm_t *mm) {
    return vmfree_shm((void *)addr, mm);
}

int syscall_routine_shm_free(shm_id_t id, task_t *task) {
    rwsem_acquire_read(&_shm_tree_lock);

    struct shm comp = { .id = id };
    struct shm *s   = (struct shm *)rbtree_find(&_shm_tree, &comp.node);

    if (!s || task->shm != s->owner) {
        rwsem_release_read(&_shm_tree_lock);
        return -EINVAL;
    }

    rwsem_release_read(&_shm_tree_lock); // Safe to do this; owner lock is still held
    shm_owner_unref(s);

    return 0;
}

void shm_init() {
    rbtree_init(&_shm_tree, shm_cmp);
}