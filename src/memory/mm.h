#pragma once

#include "detect.h"
#include "kernel.h"
#include "lib/structures/list.h"
#include "lib/structures/rbtree.h"
#include "lib/sync.h"

#include <stdint.h>

#define _MM_CONSTANTS
#include "constants.h"
#undef _MM_CONSTANTS

/**
 * Basic paradigm for choosing between ptr_t, physptr_t, physptr32_t, and pointers as function args/return values:
 *
 *  - If the address is a kernel virtual address, use a pointer (e.g. void *)
 *  - If the address is a user virtual address, use ptr_t (as it may not be mapped in the active mm)
 *    - NOTE: any functions taking in a user virtual address will also take a (mm_t *)
 *  - If the address is a physical address, use physptr_t (or physptr32_t if it needs to be <4G)
 */

// prev_free and next_free are indices in the frame table
struct phys_mem_free_frame {
    frame_t prev_free : PHYS_FRAME_BITS;
    frame_t next_free : PHYS_FRAME_BITS;

    // most significant bit is usable; all others are refcnt
    uint32_t flags : 24;
} __attribute__((packed));
typedef struct phys_mem_free_frame phys_mem_free_frame_t;

extern phys_mem_free_frame_t *phys_mem_frame_map;
extern phys_mem_free_frame_t *phys_mem_frame_map_next_free;

static inline frame_t encode_struct_frame_ptr(phys_mem_free_frame_t *frame) {
    return ((ptr_t)frame - (ptr_t)phys_mem_frame_map) / sizeof(phys_mem_free_frame_t);
}
static inline phys_mem_free_frame_t *decode_struct_frame_ptr(frame_t frame) {
    return (phys_mem_free_frame_t *)((frame * sizeof(phys_mem_free_frame_t)) + (ptr_t)phys_mem_frame_map);
}
// Converts the virtual address of a phys_mem_free_frame_t to the physical address of its corresponding frame
static inline physptr_t frame_to_phys(phys_mem_free_frame_t *frame) {
    return encode_struct_frame_ptr(frame) << PAGE_ALIGN_BITS;
}
// Converts a physical address to the virtual address of its corresponding phys_mem_free_frame_t
static inline phys_mem_free_frame_t *phys_to_frame(physptr_t phys) {
    return decode_struct_frame_ptr(phys >> PAGE_ALIGN_BITS);
}

static inline int is_userspace(void *virt) {
    return ((ptr_t)virt >= KERNEL_START_ADDR) ? 0 : 1;
}
static inline void *phys_to_virt(physptr_t phys) {
    return (void *)(phys + HHDM_OFFSET);
}
static inline physptr_t virt_to_phys(void *virt) {
    return (physptr_t)virt - HHDM_OFFSET;
}
static inline phys_mem_free_frame_t *virt_to_frame(void *virt) {
    return phys_to_frame(virt_to_phys(virt));
}

typedef uint64_t pte_t;

static inline bool pte_present(pte_t e) {
    return e & PAGE_FLAG_PRESENT;
}
static inline physptr_t pte_to_phys(pte_t e) {
    return e & PAGE_PHYS_MASK;
}
static inline void *pte_to_virt(pte_t e) {
    return phys_to_virt(e & PAGE_PHYS_MASK);
}
static inline pte_t *pte_to_table(pte_t e) {
    return phys_to_virt(e & PAGE_PHYS_MASK);
}
static inline phys_mem_free_frame_t *pte_to_frame(pte_t e) {
    return phys_to_frame(e & PAGE_PHYS_MASK);
}
static inline pte_t pte_make(physptr_t p, uint64_t flags) {
    return (p & PAGE_PHYS_MASK) | flags;
}

typedef uint8_t vma_flags_t;

#define VMA_RW   0x01
#define VMA_USER 0x02
#define VMA_EXEC 0x04

#define VMA_UC_STRONG 0x10
#define VMA_NON_ANON  0x20 // If this is set, don't unref the frame on vmfree()

// For vmalloc() only
#define VMALLOC_ZERO  0x40 // Automatically set by memmap syscall
#define VMALLOC_FIXED 0x80

// Physical memory manager
typedef struct kernel_memory_map {
    size_t mem_entry_count;
    struct limine_memmap_entry **mem_entries;
} kernel_memory_map_t;

typedef struct mm {
    uint64_t cr3; // Must be first

    pte_t *pml4;

    atomic_int ref_cnt;
    rwsem_t lock;

    rbtree_t tree; // For userspace mappings only [0x0 - 0x00007FFFFFFFFFFF]
} mm_t;

typedef struct vm_area vm_area_t;

struct vm_area {
    rbnode_t node;

    ptr_t start;
    ptr_t end;

    mm_t *mm;

    vma_flags_t flags;

    /**
     * Got this idea from linux; this stores the largest gap of free virtual memory to the left of this area.
     * This will either be the gap between this area and its left child or between
     */
    unsigned long largest_left_gap;
};

void init_memory_manager(void);

// Page memory manager
extern pte_t *kernel_pml4;
extern uint64_t kernel_pml4_phys;

extern mm_t *kernel_mm;

uint64_t get_cr3_addr(void);
void set_cr3_addr(uint64_t cr3);
void init_paging(void);
void populate_kernel_half_pml4(void);

// These take a ptr_t instead of a (void *) because they might operate on an mm other than the active one
physptr_t get_physaddr(ptr_t virt, mm_t *mm);
physptr32_t get_physaddr32(ptr_t virt, mm_t *mm);

void free_user_page_table(pte_t *pml4);

// Physical memory manager
extern struct kernel_memory_map memmap;

uint32_t phys_mem_ref_frame(phys_mem_free_frame_t *frame);
uint32_t phys_mem_unref_frame(phys_mem_free_frame_t *frame);

physptr_t find_next_free_frame(void);

// Virtual memory manager

uint64_t *alloc_paging_node(void);

vm_area_t *vmlookup(void *virt, mm_t *mm);
int vmmap(physptr_t phys_start, void *virt_start, size_t len, vma_flags_t requested_flags, vm_area_t **out, mm_t *mm);
int vmalloc(void *virt_hint, size_t size, vma_flags_t requested_flags, vm_area_t **out, mm_t *mm);
void vmfree(vm_area_t *vma, mm_t *mm);
// Only for use while destroying an mm
void vm_destroy_area(vm_area_t *vma);

int vma_clone_nolock(vm_area_t *old_vma, mm_t *dest, mm_t *src, vm_area_t **out);

void flush_tlb_range(ptr_t start, ptr_t end, mm_t *mm);

mm_t *mm_new(void);
mm_t *mm_clone(mm_t *mm);

// These return the old val
int mm_ref(mm_t *mm);
int mm_unref(mm_t *mm);