#include "arch/x86_64/apic/apic.h"
#include "arch/x86_64/irq.h"
#include "cpu/cpu.h"
#include "kernel.h"
#include "lib/stdio.h"
#include "memory/detect.h"
#include "memory/kmalloc.h"
#include "memory/mm.h"

#include <stdint.h>

// TODO: figure out on core-by-core basis if TLB shootdown is needed

pte_t *kernel_pml4;
uint64_t kernel_pml4_phys;

// return current cr3 address i.e. root pml4 pointer address
uint64_t get_cr3_addr() {
    uint64_t cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3)); // Read the CR3 register

    return cr3;
}

void set_cr3_addr(uint64_t cr3) {
    asm volatile("movq %0, %%cr3" : : "r"(cr3));
}

// pml4 = pointer map level 4, pdpt = page directory pointer table, pd = page directory, pt = page table
static inline void addr_split(uint64_t virt, uint32_t *pml4, uint32_t *pdpt, uint32_t *pd, uint32_t *pt) {
    *pml4 = ((virt) >> 39) & 0x1FF; // 39-47
    *pdpt = ((virt) >> 30) & 0x1FF; // 30-38
    *pd   = ((virt) >> 21) & 0x1FF; // 21-29
    *pt   = ((virt) >> 12) & 0x1FF; // 12-20
}

void init_paging() {
    kernel_pml4_phys = get_cr3_addr();
    kernel_pml4      = phys_to_virt(kernel_pml4_phys);

    if (!kernel_pml4_phys) {
        printf("\nNo page table! Halt.\n");
        hcf();
    }

    printf("Page table vaddr: %p, phys addr: %p\n", kernel_pml4, kernel_pml4_phys);
}

void populate_kernel_half_pml4() {
    for (int i = 256; i < 512; i++) {
        if (!pte_present(kernel_pml4[i])) {
            physptr_t phys = find_next_free_frame();

            void *virt = phys_to_virt(phys);
            memset(virt, 0, PAGE_LEN);

            kernel_pml4[i] = pte_make(phys, PAGE_FLAGS_KERNEL_EX);
        }
    }
}

void free_user_page_table(pte_t *pml4) {
    for (size_t pml4_i = 0; pml4_i < 256; pml4_i++) {
        pte_t pml4e = pml4[pml4_i];
        if (!pte_present(pml4e)) continue;

        pte_t *pdpt = pte_to_virt(pml4e);
        for (size_t pdpt_i = 0; pdpt_i < 512; pdpt_i++) {
            pte_t pdpte = pdpt[pdpt_i];
            if (!pte_present(pdpte)) continue;

            // 1 GiB huge page?
            /* if (pdpte & PTE_PS) {
                free_page((void *)pte_to_phys(pdpte));
                continue;
            } */

            pte_t *pd = pte_to_virt(pdpte);
            for (size_t pd_i = 0; pd_i < 512; pd_i++) {
                pte_t pde = pd[pd_i];
                if (!pte_present(pde)) continue;

                // 2 MiB huge page?
                /* if (pde & PTE_PS) {
                    free_page((void *)pte_to_phys(pde));
                    continue;
                } */

                phys_mem_unref_frame(pte_to_frame(pde)); // free page table
            }
            phys_mem_unref_frame(pte_to_frame(pdpte)); // free page directory
        }
        phys_mem_unref_frame(pte_to_frame(pml4e)); // free pdpt
    }
    phys_mem_unref_frame(virt_to_frame(pml4)); // free pml4
}