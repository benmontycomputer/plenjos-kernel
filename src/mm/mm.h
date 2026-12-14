#pragma once

#include "kernel.h"
#include "lib/structures/list.h"
#include "lib/structures/rbtree.h"
#include "lib/sync.h"
#include "limine.h"

#include <stdint.h>

#define _MM_DEFS
#include "defs.h"
#undef _MM_DEFS

struct shm;

/**
 * Basic paradigm for choosing between ptr_t, physptr_t, physptr32_t, and pointers as function args/return values:
 *
 *  - If the address is a kernel virtual address, use a pointer (e.g. void *)
 *  - If the address is a user virtual address, use ptr_t (as it may not be mapped in the active mm)
 *    - NOTE: any functions taking in a user virtual address will also take a (mm_t *)
 *  - If the address is a physical address, use physptr_t (or physptr32_t if it needs to be <4G)
 */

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

uint32_t phys_mem_ref_frame(phys_mem_free_frame_t *frame);
uint32_t phys_mem_unref_frame(phys_mem_free_frame_t *frame);

physptr_t find_next_free_frame(void);

void parse_memmap_limine(struct limine_memmap_response *memmap_response);
void detect_memory(struct limine_memmap_response *memmap_response);

// Virtual memory manager

uint64_t *alloc_paging_node(void);

// DO NOT USE IN SMP CONTEXT; just for acpi tables
bool vm_is_mapped(void *virt, mm_t *mm);
int vmmap(physptr_t phys_start, void *virt_start, size_t len, vma_flags_t requested_flags, vm_area_t **out, mm_t *mm);
// IMPORTANT: make sure to ref shm first!
int vmmap_shm(struct shm *shm, void *virt_start, size_t len, vma_flags_t requested_flags, vm_area_t **out, mm_t *mm);
int vmalloc(void *virt_hint, size_t size, vma_flags_t requested_flags, vm_area_t **out, mm_t *mm);
int vmfree_shm(void *virt, mm_t *mm);
// Releases a VMA's frames and the VMA itself, without updating any page tables.
void vm_destroy_area(vm_area_t *vma);

// This DOES insert it into the tree
int vma_clone_nolock(vm_area_t *old_vma, mm_t *dest, mm_t *src, vm_area_t **out);

void flush_tlb_range(ptr_t start, ptr_t end, mm_t *mm);

mm_t *mm_new(void);
mm_t *mm_clone(mm_t *mm);

// These return the old val
int mm_ref(mm_t *mm);
int mm_unref(mm_t *mm);

int vm_page_fault_handler(mm_t *mm, ptr_t faulting_addr);

int copy_to_user_buf(void *dest, const void *src, size_t count, bool override_write_check, mm_t *mm);
int copy_to_kernel_buf(void *dest, const void *src, size_t count, mm_t *mm);
ssize_t strnlen_user(mm_t *mm, uint64_t user_ptr, size_t max_len);

void ipi_tlb_shootdown_routine(registers_t *regs, void *data);