#include "arch/x86_64/apic/apic.h"
#include "arch/x86_64/common.h"
#include "arch/x86_64/irq.h"
#include "cpu/cpu.h"
#include "lib/kmalloc.h"
#include "lib/special_mem/fixed_size_allocator.h"
#include "lib/stdio.h"
#include "mm/mm.h"
#include "proc/scheduler.h"
#include "proc/shm.h"
#include "proc/task.h"
#include "syscall/syscall_helpers.h"

#include <stdint.h>

static fixed_size_allocator_t _vma_fsa = FSA_DEFAULT(sizeof(vm_area_t));

static vm_area_t *_vmlookup_nolock(void *virt, mm_t *mm) {
    vm_area_t vma = { 0 };
    vma.start     = (ptr_t)virt;

    vm_area_t *res = (vm_area_t *)rbtree_find_or_closest_predecessor(&mm->tree, &vma.node);
    if (!res || res->start > (uint64_t)virt || res->end <= (uint64_t)virt) {
        res = NULL;
    }
    return res;
}

static bool _vmlookup_range_is_occupied_nolock(ptr_t start, ptr_t end, mm_t *mm) {
    if (end <= start) {
        panic("_vmlookup_range_is_occupied_nolock(): no range (%p to %p)!\n", start, end);
    }

    vm_area_t vma = { 0 };
    vma.start     = end - 1;

    vm_area_t *res = (vm_area_t *)rbtree_find_or_closest_predecessor(&mm->tree, &vma.node);
    if (!res || res->end <= start) {
        return false;
    }
    return true;
}

bool vm_is_mapped(void *virt, mm_t *mm) {
    rwsem_acquire_read(&mm->lock);

    vm_area_t *res = _vmlookup_nolock(virt, mm);

    rwsem_release_read(&mm->lock);
    return !!res;
}

static uint64_t pt_flags_from_vma_flags(vma_flags_t flags) {
    return PAGE_FLAG_PRESENT | PAGE_FLAG_WRITE | ((flags & VMA_USER) ? PAGE_FLAG_USER : 0);
}

static uint64_t page_flags_from_vma_flags(vma_flags_t flags) {
    uint64_t page_flags = 0;
    if (flags & VMA_USER) {
        page_flags |= PAGE_FLAG_USER;
        if ((flags & VMA_TYPE_MASK) == VMA_TYPE_NON_ANON) {
            page_flags |= PAGE_FLAG_PRESENT;
        }
    } else {
        page_flags |= PAGE_FLAG_PRESENT;
    }
    if (flags & VMA_RW) {
        page_flags |= PAGE_FLAG_WRITE;
    }
    if (!(flags & VMA_EXEC)) {
        page_flags |= PAGE_FLAG_NX;
    }
    if (flags & VMA_UC_STRONG) {
        page_flags |= PAGE_FLAG_CACHE_DISABLE | PAGE_FLAG_WRITE_THROUGH;
    }

    return page_flags;
}

// Does everything except mapping pages and inserting into the tree
static int _vm_prepare_range_nolock(void *virt_start, size_t len, vma_flags_t requested_flags, mm_t *mm,
                                    uint64_t *pt_flags_out, uint64_t *page_flags_out, ptr_t *start_out, ptr_t *end_out,
                                    vm_area_t **out) {
    // Reject empty ranges and ranges whose end would wrap around to prevent panics on certain values of len, which can
    // come from userland
    if (len == 0 || len > UINT64_MAX - (ptr_t)virt_start - (PAGE_LEN - 1)) {
        return -EINVAL;
    }

    ptr_t start = (ptr_t)virt_start & ~0xFFFULL;
    ptr_t end   = (start + len + ((ptr_t)virt_start - start) + PAGE_LEN - 1) & ~0xFFFULL;
try_range:
    if (start < PAGE_LEN || _vmlookup_range_is_occupied_nolock(start, end, mm)) {
        if (requested_flags & VMALLOC_FIXED) return -EEXIST;
        start += PAGE_LEN;
        end   += PAGE_LEN;
        goto try_range;
    }

    if (start <= USER_END_ADDR && (end - 1) <= USER_END_ADDR) {
        // In bounds
        if (!(requested_flags & VMA_USER)) {
            return -EFAULT;
        }
    } else if (start >= KERNEL_START_ADDR && (end - 1) <= KERNEL_END_ADDR) {
        if (requested_flags & VMA_USER) {
            return -EFAULT;
        }
    } else {
        // Straddles user and kernel space or hits the non-canonical hole
        return -EFAULT;
    }

    vm_area_t *vma = fsa_alloc(&_vma_fsa);
    if (!vma) {
        kout(KERNEL_WARN, "_vm_prepare_range_nolock(): OOM: fsa_alloc() failed!\n");
        return -ENOMEM;
    }

    if (requested_flags & VMA_USER) {
        vma->flags |= VMA_USER;
    }
    if (requested_flags & VMA_RW) {
        vma->flags |= VMA_RW;
    }
    if (requested_flags & VMA_EXEC) {
        vma->flags |= VMA_EXEC;
    }
    if (requested_flags & VMA_UC_STRONG) {
        vma->flags |= VMA_UC_STRONG;
    }
    vma->flags |= (requested_flags & VMA_TYPE_MASK);

    vma->start = start;
    vma->end   = end;
    vma->mm    = mm;

    *pt_flags_out   = pt_flags_from_vma_flags(vma->flags);
    *page_flags_out = page_flags_from_vma_flags(vma->flags);
    *start_out      = start;
    *end_out        = end;

    if (out) *out = vma;
    return 0;
}

// pml4 = pointer map level 4, pdpt = page directory pointer table, pd = page directory, pt = page table
static inline void addr_split(uint64_t virt, uint32_t *pml4, uint32_t *pdpt, uint32_t *pd, uint32_t *pt) {
    *pml4 = ((virt) >> 39) & 0x1FF; // 39-47
    *pdpt = ((virt) >> 30) & 0x1FF; // 30-38
    *pd   = ((virt) >> 21) & 0x1FF; // 21-29
    *pt   = ((virt) >> 12) & 0x1FF; // 12-20
}

// TODO: when this is in a loop, we can save finding most page tables every time, as they will be sequential.
static inline int map_page(physptr_t phys, ptr_t virt, uint64_t pt_flags, uint64_t page_flags, bool zero, mm_t *mm,
                           physptr_t *phys_out) {
    int res = 0;
    if (!phys) {
        if ((page_flags & PAGE_FLAG_PRESENT)) {
            phys = find_next_free_frame();
            if (!phys) {
                res = -ENOMEM;
                goto cleanup;
            }
        } else {
            phys = SWAP_FRAME_UNMAPPED;
        }
    }

    uint32_t i_pml4, i_pdpt, i_pd, i_pt;
    pte_t *pdpt_table, *pd_table, *pt_table;

    addr_split(virt, &i_pml4, &i_pdpt, &i_pd, &i_pt);

    // Search for a page directory pointer table; create if not found
    if (!pte_present(mm->pml4[i_pml4])) {
        // Allocate a new page directory pointer table and add it to the pml4 table
        pdpt_table = alloc_paging_node();
        if (!pdpt_table) return -ENOMEM;
        mm->pml4[i_pml4] = pte_make(virt_to_phys(pdpt_table), pt_flags);
    } else {
        // Retrieve the page directory pointer table, making sure to discard unnecessary bits.
        pdpt_table = pte_to_table(mm->pml4[i_pml4]);
    }

    // Search for a page directory table; create if not found
    if (!pte_present(pdpt_table[i_pdpt])) {
        // Allocate a new page directory table and add it to the page directory pointer table
        pd_table = alloc_paging_node();
        if (!pd_table) return -ENOMEM;
        pdpt_table[i_pdpt] = pte_make(virt_to_phys(pd_table), pt_flags);
    } else {
        // Retrieve the page directory table, making sure to discard unnecessary bits
        pd_table = pte_to_table(pdpt_table[i_pdpt]);
    }

    // Search for a page table; create if not found
    if (!pte_present(pd_table[i_pd])) {
        // Allocate a new page table and add it to the page directory table
        pt_table = alloc_paging_node();
        if (!pt_table) return -ENOMEM;
        pd_table[i_pd] = pte_make(virt_to_phys(pt_table), pt_flags);
    } else {
        // Retrieve the page table, making sure to discard unnecessary bits
        pt_table = pte_to_table(pd_table[i_pd]);
    }

    if (page_flags & PAGE_FLAG_PRESENT) {
        pt_table[i_pt] = pte_make(phys, page_flags);
    } else {
        if (phys & PAGE_FLAG_PRESENT) {
            panic("map_page(): trying to map non-present page, but phys has the present bit set!\n");
        }
        pt_table[i_pt] = phys;
    }

    if (zero && (page_flags & PAGE_FLAG_PRESENT)) {
        memset(phys_to_virt(phys), 0, PAGE_LEN);
    }

    // TODO: if the steps after finding free frame can fail, we must unref that frame
cleanup:
    if (res == 0 && phys_out) *phys_out = phys;
    return res;
}

// Clears the page table entry for v if the tables exist
static void _clear_pte_nolock(ptr_t v, mm_t *mm) {
    uint32_t i_pml4, i_pdpt, i_pd, i_pt;
    addr_split((uint64_t)v, &i_pml4, &i_pdpt, &i_pd, &i_pt);

    pte_t entry = mm->pml4[i_pml4];
    if (!pte_present(entry)) return;
    entry = pte_to_table(entry)[i_pdpt]; // now entry = pdpt_entry

    if (!pte_present(entry)) return;
    entry = pte_to_table(entry)[i_pd]; // now entry = pd_entry

    if (!pte_present(entry)) return;
    pte_to_table(entry)[i_pt] = 0;
}

// Frees the frames mapped in [start, failed) and unmaps them. Caller must hold write on mm->lock. Pages were never used
// so no TLB flush needed.
static void cleanup_frames(ptr_t start, ptr_t failed, mm_t *mm) {
    for (ptr_t v = start; v < failed; v += PAGE_LEN) {
        physptr_t phys = get_physaddr(v, mm);
        if (phys) {
            phys_mem_unref_frame(phys_to_frame(phys));
        }
        _clear_pte_nolock(v, mm);
    }
}

static void cleanup_frames_no_unref(ptr_t start, ptr_t failed, mm_t *mm) {
    for (ptr_t v = start; v < failed; v += PAGE_LEN) {
        _clear_pte_nolock(v, mm);
    }
}

int vmalloc(void *virt_hint, size_t size, vma_flags_t requested_flags, vm_area_t **out, mm_t *mm) {
    rwsem_acquire_write(&mm->lock);

    // TODO: check for user flag and validate that we actually pick a virtual memory address in user/kernel range
    // TODO: once we search for a range, honor requested_flags' FIXED option
    if ((requested_flags & VMA_TYPE_MASK) != VMA_TYPE_ANON) {
        panic("vmalloc(): non-ANON type requested!\n");
    }

    uint64_t pt_flags, page_flags;
    ptr_t start, end;
    vm_area_t *vma = NULL;
    int res
        = _vm_prepare_range_nolock(virt_hint, size, requested_flags, mm, &pt_flags, &page_flags, &start, &end, &vma);
    if (res) {
        if (out) *out = NULL;
        goto cleanup;
    }

    bool zero = !!(requested_flags & VMALLOC_ZERO);

    // The entire area is clear
    // Map as many pages as needed to fill the range
    for (ptr_t v = start; v < end; v += PAGE_LEN) {
        res = map_page(0ULL, v, pt_flags, page_flags, zero, mm, NULL);
        if (!res) continue;

        kout(KERNEL_WARN, "vmalloc(): map_page() failure, res %d\n", res);
        cleanup_frames(start, v, mm);
        fsa_free(&_vma_fsa, vma);
        if (out) *out = NULL;
        goto cleanup;

        // No TLB flush is needed because we are allocating fresh vmem.
    }

    rbtree_insert(&mm->tree, &vma->node);
    if (out) *out = vma;

cleanup:
    rwsem_release_write(&mm->lock);
    return res;
}

// The alloc func should return a kernel-mapped pointer
int vmmap(physptr_t phys_start, void *virt_start, size_t len, vma_flags_t requested_flags, vm_area_t **out, mm_t *mm) {
    rwsem_acquire_write(&mm->lock);

    requested_flags |= VMALLOC_FIXED;

    uint64_t pt_flags, page_flags;
    ptr_t start, end;
    vm_area_t *vma = NULL;
    int res
        = _vm_prepare_range_nolock(virt_start, len, requested_flags, mm, &pt_flags, &page_flags, &start, &end, &vma);
    if (res) {
        if (out) *out = NULL;
        goto cleanup;
    }

    if (!(requested_flags & VMA_TYPE_MASK) || (requested_flags & VMA_TYPE_MASK) == VMA_TYPE_ANON) {
        panic("vmmap() called without a type or with anon type!\n");
    }

    // The entire area is clear
    // Map as many pages as needed to fill the range
    for (ptr_t v = start; v < end; v += PAGE_LEN) {
        physptr_t phys = phys_start + v - start;
        res            = map_page(phys, v, pt_flags, page_flags, false, mm, NULL);
        if (!res) continue;

        kout(KERNEL_WARN, "vmmap(): map_page() failure (OOM?)\n");
        cleanup_frames_no_unref(start, v, mm);
        fsa_free(&_vma_fsa, vma);
        if (out) *out = NULL;
        goto cleanup;

        // No TLB flush is needed because we are allocating fresh vmem.
    }

    rbtree_insert(&mm->tree, &vma->node);
    if (out) *out = vma;

cleanup:
    rwsem_release_write(&mm->lock);
    return res;
}

// IMPORTANT: make sure to ref shm first!
int vmmap_shm(struct shm *shm, void *virt_hint, size_t len, vma_flags_t requested_flags, vm_area_t **out, mm_t *mm) {
    // TODO: check for user flag and validate that we actually pick a virtual memory address in user/kernel range
    // TODO: once we search for a range, honor requested_flags' FIXED option

    rwsem_acquire_write(&mm->lock);

    uint64_t pt_flags, page_flags;
    ptr_t start, end;
    vm_area_t *vma = NULL;
    int res = _vm_prepare_range_nolock(virt_hint, len, requested_flags, mm, &pt_flags, &page_flags, &start, &end, &vma);
    if (res) {
        if (out) *out = NULL;
        goto cleanup;
    }

    vma->backing = shm;

    if ((requested_flags & VMA_TYPE_MASK) != VMA_TYPE_SHM) {
        panic("vmmap_shm() called w/ type != shm!\n");
    }

    // The entire area is clear
    // Map as many pages as needed to fill the range
    for (ptr_t v = start; v < end; v += PAGE_LEN) {
        physptr_t phys = shm->frames[(v - start) / PAGE_LEN];
        res            = map_page(phys, v, pt_flags, page_flags, false, mm, NULL);
        if (!res) continue;

        kout(KERNEL_WARN, "vmmap_shm(): map_page() failure (OOM?)\n");
        cleanup_frames_no_unref(start, v, mm);
        fsa_free(&_vma_fsa, vma);
        if (out) *out = NULL;
        goto cleanup;

        // No TLB flush is needed because we are allocating fresh vmem.
    }

    rbtree_insert(&mm->tree, &vma->node);
    if (out) *out = vma;

cleanup:
    rwsem_release_write(&mm->lock);
    return res;
}

static void vma_unref_backing(vm_area_t *vma) {
    switch (vma->flags & VMA_TYPE_MASK) {
    case VMA_TYPE_ANON: {
        for (ptr_t v = vma->start; v < vma->end; v += PAGE_LEN) {
            physptr_t phys = get_physaddr(v, vma->mm);
            if (phys) {
                phys_mem_unref_frame(phys_to_frame(phys));
            }
        }
        break;
    }
    case VMA_TYPE_NON_ANON: {
        // Do nothing
        break;
    }
    case VMA_TYPE_SHM: {
        struct shm *s = (struct shm *)vma->backing;
        shm_unref(s);
        break;
    }
    case VMA_TYPE_FILE:
    default: {
        panic("vma_unref_backing(): invalid shared vma type %u!\n", vma->flags & VMA_TYPE_MASK);
        break;
    }
    }
}

// Releases a VMA's frames and the VMA itself, without updating any page tables.
void vm_destroy_area(vm_area_t *vma) {
    vma_unref_backing(vma);
    fsa_free(&_vma_fsa, vma);
}

// Caller must free the backing
static void _vmfree_nolock(vm_area_t *vma, mm_t *mm) {
    int res = rbtree_remove(&mm->tree, &vma->node);
    if (res) {
        panic("_vmfree_nolock(): couldn't remove from tree!\n");
    }

    uint32_t i_pml4, i_pdpt, i_pd, i_pt;
    pte_t *pdpt_table, *pd_table, *pt_table;

    for (ptr_t v = vma->start; v < vma->end; v += PAGE_LEN) {
        addr_split(v, &i_pml4, &i_pdpt, &i_pd, &i_pt);

        // Search for a page directory pointer table; create if not found
        if (!pte_present(mm->pml4[i_pml4])) {
            panic("_vmfree_nolock(): missing pml4_table entry!\n");
        } else {
            pdpt_table = pte_to_table(mm->pml4[i_pml4]);
        }

        // Search for a page directory table; create if not found
        if (!pte_present(pdpt_table[i_pdpt])) {
            panic("_vmfree_nolock(): missing pdpt_table entry!\n");
        } else {
            pd_table = pte_to_table(pdpt_table[i_pdpt]);
        }

        // Search for a page table; create if not found
        if (!pte_present(pd_table[i_pd])) {
            panic("_vmfree_nolock(): missing pd_table entry!\n");
        } else {
            pt_table = pte_to_table(pd_table[i_pd]);
        }

        // TODO: once we add freeing for anonymous mappings, this may have to switch to unsetting present or something
        // so the anon handler can free the pages after flushing tlb. However, it must also ensure that this doesn't get
        // confused for a swap index.
        pt_table[i_pt] = 0ULL;
    }

    flush_tlb_range(vma->start, vma->end, mm);

    fsa_free(&_vma_fsa, vma);
}

int vmfree_shm(void *virt, mm_t *mm) {
    rwsem_acquire_write(&mm->lock);

    vm_area_t *vma = _vmlookup_nolock(virt, mm);
    if (!vma) {
        rwsem_release_write(&mm->lock);
        return -EINVAL;
    }

    if ((vma->flags & VMA_TYPE_MASK) != VMA_TYPE_SHM) {
        rwsem_release_write(&mm->lock);
        return -EINVAL;
    }

    struct shm *s = vma->backing; // grab it before the VMA is freed
    if (vma->start == (ptr_t)virt) {
        _vmfree_nolock(vma, mm);

        rwsem_release_write(&mm->lock);
        shm_unref(s);
        return 0;
    } else {
        rwsem_release_write(&mm->lock);
        return -EINVAL;
    }
}

static atomic_bool flush_pending[MAX_CORES];
static atomic_flag shootdown_lock = ATOMIC_FLAG_INIT;

static inline void reload_cr3() {
    uint64_t cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    asm volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
}

static void service_flush() {
    uint32_t curr = get_curr_core();
    if (atomic_load(&flush_pending[curr])) {
        reload_cr3();
        atomic_store(&flush_pending[curr], false);
    }
}

void ipi_tlb_shootdown_routine(registers_t *regs, void *data) {
    service_flush();
    apic_send_eoi();
}

static void flush_tlb_all() {
    bool _i       = irq_save();
    uint32_t self = get_curr_core();

    while (atomic_flag_test_and_set(&shootdown_lock)) service_flush();

    reload_cr3();
    if (smp_loaded) {
        for (uint32_t i = 0; i < get_n_cores(); i++) {
            if (i == self || !cpu_cores[i].online) continue;
            atomic_store(&flush_pending[i], true);
            send_ipi(cpu_cores[i].lapic_id, IPI_TLB_SHOOTDOWN_IRQ + 32);
        }
        for (uint32_t i = 0; i < get_n_cores(); i++) {
            while (atomic_load(&flush_pending[i])) {
                service_flush();
                asm volatile("pause");
            }
        }
    }

    atomic_flag_clear(&shootdown_lock);
    irq_restore(_i);
}

// MAKE SURE TO SEND THE IPI AFTER CALLING THIS FUNCTION
static inline void __native_flush_tlb_single(uint64_t addr) {
    asm volatile("invlpg (%0)" ::"r"(addr) : "memory");
}

void flush_tlb_range(ptr_t start, ptr_t end, mm_t *mm) {
    // TODO: implement
    flush_tlb_all();
}

int vma_clone_nolock(vm_area_t *old_vma, mm_t *dest, mm_t *src, vm_area_t **out) {
    if ((old_vma->flags & VMA_TYPE_MASK) == VMA_TYPE_SHM) {
        int res = vmmap_shm(old_vma->backing, (void *)old_vma->start, old_vma->end - old_vma->start, VMALLOC_FIXED | old_vma->flags, out, dest);
        if (res) {
            kout(KERNEL_WARN, "vma_clone_nolock(): vmmap_shm returned %d\n", res);
        } else {
            shm_ref(old_vma->backing);
        }
        return res;
    }

    uint64_t pt_flags, page_flags, start, end;
    vm_area_t *vma = NULL;
    int res = _vm_prepare_range_nolock((void *)old_vma->start, old_vma->end - old_vma->start, old_vma->flags, dest,
                                       &pt_flags, &page_flags, &start, &end, &vma);
    if (res) {
        if (res == -ENOMEM) {
            // Only acceptable error
            if (out) *out = NULL;
            return -ENOMEM;
        }
        panic("vma_clone_nolock(): _vm_prepare_range_nolock failed (res %d)\n", res);
    }
    if (start != old_vma->start || end != old_vma->end || old_vma->end <= old_vma->start) {
        panic("vma_clone_nolock(): start %p->%p or end %p->%p not proper!\n", old_vma->start, start, old_vma->end, end);
    }

    res = rbtree_insert(&dest->tree, &vma->node);
    if (res) {
        panic("vma_clone_nolock(): rbtree_insert returned %d!\n", res);
    }

    if ((old_vma->flags & VMA_TYPE_MASK) != VMA_TYPE_ANON) {
        // Direct map
        switch (old_vma->flags & VMA_TYPE_MASK) {
        case VMA_TYPE_NON_ANON: {
            for (ptr_t pos = start; pos < end; pos += PAGE_LEN) {
                physptr_t old_phys = get_physaddr(pos, src);
                if (!old_phys) {
                    panic("vma_clone_nolock(): vma not fully mapped at %p!\n", pos);
                }
                res = map_page(old_phys, pos, pt_flags, page_flags, false, dest, NULL);
                if (res) {
                    kout(KERNEL_WARN, "vma_clone_nolock(): map_page() failure, res %d\n", res);
                    int res2 = rbtree_remove(&dest->tree, &vma->node);
                    if (res2)
                        panic("vma_clone_nolock(): errored with res %d, and then couldn't remove from tree with res "
                              "%d!\n",
                              res, res2);
                    cleanup_frames_no_unref(start, pos, dest);
                    fsa_free(&_vma_fsa, vma);
                    vma = NULL;
                    goto cleanup;
                }
            }
            break;
        }
        // TODO: important: handle other types
        case VMA_TYPE_FILE:
        default: {
            panic("vma_clone_nolock(): unsupported vma type %u!\n", vma->flags & VMA_TYPE_MASK);
            break;
        }
        }
    } else {
        // Copy
        // TODO: copy-on-write
        for (ptr_t pos = start; pos < end; pos += PAGE_LEN) {
            res = map_page(0ULL, pos, pt_flags, page_flags, false, dest, NULL);
            if (res) {
                kout(KERNEL_WARN, "vma_clone_nolock(): map_page() failure, res %d\n", res);
                int res2 = rbtree_remove(&dest->tree, &vma->node);
                if (res2)
                    panic("vma_clone_nolock(): errored with res %d, and then couldn't remove from tree with res %d!\n",
                          res, res2);
                cleanup_frames(start, pos, dest);
                fsa_free(&_vma_fsa, vma);
                vma = NULL;
                goto cleanup;
            }

            physptr_t old_phys = get_physaddr(pos, src);
            if (old_phys) {
                res = copy_to_user_buf((void *)pos, phys_to_virt(old_phys), PAGE_LEN, true, dest);
                if (res) {
                    if (res == -ENOMEM) {
                        kout(KERNEL_WARN, "OOM: vma_clone_nolock(): copy_to_user_buf() failed!\n");
                        int res2 = rbtree_remove(&dest->tree, &vma->node);
                        if (res2)
                            panic("vma_clone_nolock(): errored with res %d, and then couldn't remove from tree with "
                                  "res %d!\n",
                                  res, res2);
                        cleanup_frames(start, pos + PAGE_LEN, dest);
                        fsa_free(&_vma_fsa, vma);
                        vma = NULL;
                        goto cleanup;
                    } else {
                        panic("vma_clone_nolock(): copy_to_user_buf() failed (res %d)!\n", res);
                    }
                }
            } else if (page_flags_from_vma_flags(old_vma->flags) & PAGE_FLAG_PRESENT) {
                panic("vma_clone_nolock(): should be present but not!\n");
            }
        }
    }

    // TODO: review this as more flags are added
    vma->flags = old_vma->flags;

cleanup:
    if (out) *out = vma;
    return res;
}

// For swapping pages in/out
static pte_t get_pte(ptr_t virt, mm_t *mm) {
    uint32_t pml4_index, pdpt_index, pd_index, pt_index;

    addr_split(virt, &pml4_index, &pdpt_index, &pd_index, &pt_index);

    pte_t pml4_entry = mm->pml4[pml4_index];

    if (!pte_present(pml4_entry)) return 0;

    pte_t pdpt_entry = pte_to_table(pml4_entry)[pdpt_index];

    if (!pte_present(pdpt_entry) || (pdpt_entry & PAGE_FLAG_PS)) return 0;

    pte_t pd_entry = pte_to_table(pdpt_entry)[pd_index];

    if (!pte_present(pd_entry) || (pd_entry & PAGE_FLAG_PS)) return 0;

    return pte_to_table(pd_entry)[pt_index];
}

physptr_t get_physaddr(ptr_t virt, mm_t *mm) {
    uint32_t pml4_index, pdpt_index, pd_index, pt_index;

    addr_split(virt, &pml4_index, &pdpt_index, &pd_index, &pt_index);

    pte_t pml4_entry = mm->pml4[pml4_index];

    if (!pte_present(pml4_entry)) return 0;

    pte_t pdpt_entry = pte_to_table(pml4_entry)[pdpt_index];

    if (!pte_present(pdpt_entry)) return 0;
    if (pdpt_entry & PAGE_FLAG_PS) // 1 GiB page
        return (pte_to_phys(pdpt_entry) & 0x000FFFFFC0000000ULL) + (virt & 0x3FFFFFFFULL);

    pte_t pd_entry = pte_to_table(pdpt_entry)[pd_index];

    if (!pte_present(pd_entry)) return 0;
    if (pd_entry & PAGE_FLAG_PS) // 2 MiB page
        return (pte_to_phys(pd_entry) & 0x000FFFFFFFE00000ULL) + (virt & 0x1FFFFFULL);

    pte_t pte = pte_to_table(pd_entry)[pt_index];

    if (!pte_present(pte)) return 0;

    return (pte_to_phys(pte)) + (virt & 0xFFFULL);
}

uint32_t get_physaddr32(ptr_t virt, mm_t *mm) {
    physptr_t phys = get_physaddr(virt, mm);

    if (phys >> 32) {
        printf("WARNING: get_physaddr32() called, but resulting physaddr is >32bit\n");
        return 0U;
    }

    return phys & 0xFFFFFFFF;
}

int vm_page_fault_handler(mm_t *mm, ptr_t faulting_addr) {
    rwsem_acquire_write(&mm->lock);

    int res        = 0;
    vm_area_t *vma = _vmlookup_nolock((void *)faulting_addr, mm);
    if (!vma) {
        res = -EFAULT;
        goto finish;
    }

    pte_t pte = get_pte(faulting_addr, mm);
    if (!pte) {
        res = -EFAULT;
        goto finish;
    } else if (pte_present(pte)) {
        // Something mapped it while this was waiting to run
        goto finish;
    }

    vma_flags_t type = vma->flags & VMA_TYPE_MASK;
    switch (type) {
    case VMA_TYPE_SHM: {
        // TODO: IMPORTANT: write protect
        struct shm *s = vma->backing;
        rwsem_acquire_write(&s->lock); // TODO: IMPORTANT: only read lock this
        size_t frame_idx = (faulting_addr - vma->start) / PAGE_LEN;
        if (s->frames[frame_idx] == SWAP_FRAME_UNMAPPED) {
            uint64_t page_flags = page_flags_from_vma_flags(vma->flags);
            uint64_t pt_flags   = pt_flags_from_vma_flags(vma->flags);
            if (page_flags & PAGE_FLAG_PRESENT) {
                panic(
                    "vm_page_fault_handler(): the page for vaddr %p should have always been present (not swappable)!\n",
                    faulting_addr);
            }
            physptr_t phys;
            res = map_page(0, faulting_addr & ~0xFFFULL, pt_flags, page_flags | PAGE_FLAG_PRESENT, true, mm, &phys);
            if (res) {
                rwsem_release_write(&s->lock);
                goto finish;
            }
            s->frames[frame_idx] = pte_make(phys, 0);
        } else if (s->frames[frame_idx]) {
            uint64_t page_flags = page_flags_from_vma_flags(vma->flags);
            uint64_t pt_flags   = pt_flags_from_vma_flags(vma->flags);
            if (page_flags & PAGE_FLAG_PRESENT) {
                panic(
                    "vm_page_fault_handler(): the page for vaddr %p should have always been present (not swappable)!\n",
                    faulting_addr);
            }
            res = map_page(s->frames[frame_idx], faulting_addr & ~0xFFFULL, pt_flags, page_flags | PAGE_FLAG_PRESENT,
                           false, mm, NULL);
            if (res) {
                rwsem_release_write(&s->lock);
                goto finish;
            }
        } else {
            panic("shm frame is 0!\n");
        }
        rwsem_release_write(&s->lock);
        goto finish;
    }
    case VMA_TYPE_ANON: {
        if (pte == SWAP_FRAME_UNMAPPED) {
            uint64_t page_flags = page_flags_from_vma_flags(vma->flags);
            uint64_t pt_flags   = pt_flags_from_vma_flags(vma->flags);
            if (page_flags & PAGE_FLAG_PRESENT) {
                panic(
                    "vm_page_fault_handler(): the page for vaddr %p should have always been present (not swappable)!\n",
                    faulting_addr);
            }
            res = map_page(0, faulting_addr & ~0xFFFULL, pt_flags, page_flags | PAGE_FLAG_PRESENT, true, mm, NULL);
            goto finish;
        }
        break;
    }
    default: {
        panic("page fault on unhandled type %u!\n", type);
    }
    }

    res = -EFAULT;

finish:
    rwsem_release_write(&mm->lock);
    return res;
}

int copy_to_user_buf(void *dest, const void *src, size_t count, bool override_write_check, mm_t *mm) {
    size_t first_page_len = PAGE_LEN - ((uint64_t)dest % PAGE_LEN);
    size_t last_page_len  = ((uint64_t)dest + count) % PAGE_LEN;

    uint64_t offs = 0;

    int res = 0;

    rwsem_acquire_read(&mm->lock);
    while (offs < count) {
        uint64_t addr = (uint64_t)dest + offs;

        vm_area_t *vma = _vmlookup_nolock((void *)addr, mm);
        if (!vma) {
            res = -EFAULT;
            goto ret;
        }
        if (!(vma->flags & VMA_USER)) {
            res = -EFAULT;
            goto ret;
        }
        if (!(vma->flags & VMA_RW) && !override_write_check) {
            res = -EFAULT;
            goto ret;
        }

        physptr_t phys = get_physaddr(addr, mm);
        if (!phys) {
            rwsem_release_read(&mm->lock);
            res = vm_page_fault_handler(mm, addr);
            rwsem_acquire_read(&mm->lock);
            if (res) {
                goto ret;
            } else {
                // Don't adjust offs; just try again
                continue;
            }
        }
        void *dest = phys_to_virt(phys);

        if (offs == 0) {
            // First page (or we only need 1 page); might not have to write a full page
            size_t to_copy = (count < first_page_len) ? count : first_page_len;
            memcpy(dest, (const uint8_t *)src + offs, to_copy);
            offs += to_copy;
        } else if (offs + PAGE_LEN > count) {
            // Last page; might not have to write a full page
            memcpy(dest, (const uint8_t *)src + offs, last_page_len);
            offs += last_page_len;
        } else {
            // Full page
            memcpy(dest, (const uint8_t *)src + offs, PAGE_LEN);
            offs += PAGE_LEN;
        }
    }

ret:
    rwsem_release_read(&mm->lock);
    return res;
}

int copy_to_kernel_buf(void *dest, const void *src, size_t count, mm_t *mm) {
    size_t first_page_len = PAGE_LEN - ((uint64_t)src % PAGE_LEN);
    size_t last_page_len  = ((uint64_t)src + count) % PAGE_LEN;

    uint64_t offs = 0;

    int res = 0;

    rwsem_acquire_read(&mm->lock);
    while (offs < count) {
        uint64_t addr = (uint64_t)src + offs;

        vm_area_t *vma = _vmlookup_nolock((void *)addr, mm);
        if (!vma) {
            res = -EFAULT;
            goto ret;
        }
        if (!(vma->flags & VMA_USER)) {
            res = -EFAULT;
            goto ret;
        }

        physptr_t phys = get_physaddr(addr, mm);
        if (!phys) {
            rwsem_release_read(&mm->lock);
            res = vm_page_fault_handler(mm, addr);
            rwsem_acquire_read(&mm->lock);
            if (res) {
                goto ret;
            } else {
                // Don't adjust offs; just try again
                continue;
            }
        }
        void *src = phys_to_virt(phys);

        if (offs == 0) {
            // First page (or we only need 1 page); might not have to read a full page
            size_t to_copy = (count < first_page_len) ? count : first_page_len;
            memcpy((uint8_t *)dest + offs, src, to_copy);
            offs += to_copy;
        } else if (offs + PAGE_LEN > count) {
            // Last page; might not have to read a full page
            memcpy((uint8_t *)dest + offs, src, last_page_len);
            offs += last_page_len;
        } else {
            // Full page
            memcpy((uint8_t *)dest + offs, src, PAGE_LEN);
            offs += PAGE_LEN;
        }
    }

ret:
    rwsem_release_read(&mm->lock);
    return res;
}

// TODO: fault pages in
ssize_t strnlen_user(mm_t *mm, uint64_t user_ptr, size_t max_len) {
    size_t len  = 0;
    ssize_t res = -ENAMETOOLONG;

    rwsem_acquire_read(&mm->lock);

    while (len < max_len) {
        uint64_t addr = user_ptr + len;

        vm_area_t *vma = _vmlookup_nolock((void *)addr, mm);
        if (!vma || !(vma->flags & VMA_USER)) {
            res = -EFAULT;
            goto ret;
        }

        uint64_t page_off = addr % PAGE_LEN;
        size_t in_page    = PAGE_LEN - page_off;
        physptr_t phys    = get_physaddr(addr, mm);
        if (!phys) {
            res = -EFAULT;
            goto ret;
        }
        const char *chunk = phys_to_virt(phys);

        for (size_t i = 0; i < in_page && len < max_len; i++, len++) {
            if (chunk[i] == '\0') {
                res = (ssize_t)len;
                goto ret;
            }
        }
    }

ret:
    rwsem_release_read(&mm->lock);
    return res;
}