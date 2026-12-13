// https://github.com/baponkar/KeblaOS/blob/main/kernel/src/arch/gdt/tss.c

#include "tss.h"

#include "arch/x86_64/common.h"
#include "arch/x86_64/gdt/gdt.h"
#include "cpu/cpu.h"
#include "kernel.h"
#include "lib/stdio.h"
#include "mm/mm.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

extern uint64_t gdt_entries[MAX_CORES][num_gdt_entries];

struct tss tss_obj[MAX_CORES];
uint64_t sched_stack_top[MAX_CORES];

uint64_t kstack_bitmap[KSTACK_MAX / 64];
uint64_t kstack_mapped[KSTACK_MAX / 64];
mutex kstack_mutex = MUTEX_INIT;

uint64_t alloc_kstack() {
    bool _i = irq_save();
    mutex_lock(&kstack_mutex);

    uint64_t i = 0;
    uint64_t j = -1ULL;
    while (i < sizeof(kstack_bitmap) / sizeof(*kstack_bitmap)) {
        uint64_t bits = kstack_bitmap[i];
        if (bits != ~0ULL) {
            j = i * 64;
            while (bits % 2) {
                j++;
                bits >>= 1;
            }
            kstack_bitmap[i] |= 1ULL << (j % 64);
            break;
        }

        i++;
    }

    mutex_unlock(&kstack_mutex);
    irq_restore(_i);

    if (j == -1ULL) {
        return 0;
    }

    uint64_t stack = TSS_STACK_ADDR + (PAGE_LEN * 4 + KERNEL_STACK_SIZE) * j + PAGE_LEN * 4;
    if (!(kstack_mapped[i] & (1ULL << (j % 64)))) {
        int res = vmalloc((void *)stack, KERNEL_STACK_SIZE, VMA_RW | VMALLOC_FIXED, NULL, kernel_mm);
        if (res) {
            // TODO: handle gracefully
            panic("Stack memory creation failed with res %d!\n", res);
        }
    }
    atomic_fetch_or(&kstack_mapped[i], 1ULL << (j % 64));

    // TODO: bounds checking; management of free vmem, etc.

    stack += KERNEL_STACK_SIZE;

    kout(KERNEL_INFO, "TSS stack addr: %p\n", stack);

    return stack;
}

void free_kstack(uint64_t stack) {
    bool _i = irq_save();
    mutex_lock(&kstack_mutex);

    uint64_t j = ((stack - KERNEL_STACK_SIZE) - (PAGE_LEN * 4) - TSS_STACK_ADDR) / (PAGE_LEN * 4 + KERNEL_STACK_SIZE);
    uint64_t i = j / 64;
    if (!(kstack_bitmap[i] & (1ULL << (j % 64)))) {
        panic("free_kstack(): double free at %p!\n", stack);
    }
    kstack_bitmap[i] &= ~(1ULL << (j % 64));

    mutex_unlock(&kstack_mutex);
    irq_restore(_i);
}

void tss_init() {
    uint64_t stack = alloc_kstack();

    uint32_t curr_core = get_curr_core();

    memset(&tss_obj[curr_core], 0, sizeof(struct tss));

    sched_stack_top[curr_core]     = stack;
    tss_obj[curr_core].rsp0        = stack; // Placeholder until first task runs
    tss_obj[curr_core].iopb_offset = sizeof(struct tss);

    uint64_t tss_base  = (uint64_t)&tss_obj[curr_core];
    uint32_t tss_limit = (uint32_t)(sizeof(struct tss));

    gdt_tss_desc_t *tss_seg = (gdt_tss_desc_t *)&gdt_entries[curr_core][5];

    tss_seg->limit_0  = tss_limit & 0xFFFF;
    tss_seg->addr_0   = tss_base & 0xFFFF;
    tss_seg->addr_1   = (tss_base & 0xFF0000) >> 16;
    tss_seg->type_0   = 0x89;
    tss_seg->limit_1  = (tss_limit & 0xF0000) >> 16;
    tss_seg->addr_2   = (tss_base & 0xFF000000) >> 24;
    tss_seg->addr_3   = tss_base >> 32;
    tss_seg->reserved = 0;

    kout(KERNEL_INFO, "TSS initialized.\n");
}