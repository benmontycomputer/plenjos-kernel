#ifndef _KERNEL_MEMORY_DETECTION_H
#define _KERNEL_MEMORY_DETECTION_H

#include <limine.h>
#include <stdint.h>

extern uint64_t TSS_STACK_ADDR;
extern uint64_t KERNEL_HEAP_START_ADDR;

extern uint64_t PAGING_MODE;
extern uint64_t HHDM_OFFSET;
extern uint64_t PHYS_MEM_HEAD;

extern uint64_t PHYS_MEM_USABLE_LENGTH;
extern uint64_t PHYS_MEM_USABLE_START;
extern uint64_t PHYS_MEM_USABLE_END;

#define FRAME_FLAG_USABLE 0x800000

// This is the total amount of memory used for phys_mem_frame_map, NOT the number of entries.
extern uint64_t phys_mem_frame_map_size;

// extern uint64_t next_free_phys_frame;

void parse_memmap_limine(struct limine_memmap_response *memmap_response);
void detect_memory(struct limine_memmap_response *memmap_response);

#endif