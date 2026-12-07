#include "kernel.h"
#include "lib/lock.h"
#include "lib/stdio.h"
#include "lib/kmalloc.h"
#include "mm/mm.h"

#include <stdint.h>


__attribute__((used, section(".limine_requests"))) static volatile struct limine_paging_mode_request paging_mode_request
    = { .id = LIMINE_PAGING_MODE_REQUEST, .revision = 3 };

__attribute__((used, section(".limine_requests"))) static volatile struct limine_hhdm_request hhdm_request
    = { .id = LIMINE_HHDM_REQUEST, .revision = 3 };

uint64_t PAGING_MODE;
uint64_t HHDM_OFFSET;
uint64_t PHYS_MEM_HEAD;

uint64_t TSS_STACK_ADDR;
uint64_t KERNEL_HEAP_START_ADDR;

uint64_t PHYS_MEM_USABLE_LENGTH;
uint64_t PHYS_MEM_USABLE_START;
uint64_t PHYS_MEM_USABLE_END;

phys_mem_free_frame_t *phys_mem_frame_map;
phys_mem_free_frame_t *phys_mem_frame_map_next_free;
uint64_t phys_mem_frame_map_size;

uint64_t phys_mem_total_frames   = 0;
uint64_t last_usable_phys_frame = 0;

void parse_memmap_limine(struct limine_memmap_response *memmap_response) {
    uint64_t phys_mem_usable_frames = 0;

    memmap.mem_entries     = memmap_response->entries;
    memmap.mem_entry_count = memmap_response->entry_count;

    for (size_t i = 0; i < memmap.mem_entry_count; i++) {
        if (memmap.mem_entries[i]->type == LIMINE_MEMMAP_USABLE) {
            phys_mem_usable_frames += memmap.mem_entries[i]->length;
            last_usable_phys_frame  = memmap.mem_entries[i]->base + memmap.mem_entries[i]->length - PAGE_LEN;
        }

        phys_mem_total_frames += memmap.mem_entries[i]->length;
    }

    phys_mem_frame_map_size = ((phys_mem_total_frames + PAGE_LEN - 1) / PAGE_LEN) * sizeof(phys_mem_free_frame_t);

    printf("Total usable physical memory: %dMiB\nTotal physical memory: %dMiB\nLast usable physical frame: %p\nNeed "
           "to allocate %dMiB for table.\n",
           (int)(phys_mem_usable_frames >> 20), (int)(phys_mem_total_frames >> 20), last_usable_phys_frame,
           (int)(phys_mem_frame_map_size >> 20));

    for (size_t i = 0; i < memmap.mem_entry_count; i++) {
        uint64_t base   = memmap.mem_entries[i]->base;
        uint64_t length = memmap.mem_entries[i]->length;
        uint64_t type   = memmap.mem_entries[i]->type;

        if (type == LIMINE_MEMMAP_USABLE) {
            if (length >= (phys_mem_frame_map_size + PAGE_LEN)) {
                phys_mem_frame_map = phys_to_virt(base);
                memset(phys_mem_frame_map, 0, phys_mem_frame_map_size);

                phys_mem_free_frame_t *frame = phys_to_frame(base);
                phys_mem_free_frame_t *end   = phys_to_frame(base + phys_mem_frame_map_size);
                while (frame < end) {
                    frame->flags = FRAME_FLAG_USABLE | 0x1;
                    frame++;
                }

                break;
            }
        }
    }

    printf("Physical memory frame map allocated at %p\n", phys_mem_frame_map);

    if (!phys_mem_frame_map) {
        printf("No suitable memory block found. Halt!\n");
        hcf();
    }

    phys_mem_free_frame_t *prev_free_frame = NULL;

    for (size_t i = 0; i < memmap.mem_entry_count; i++) {
        uint64_t base   = memmap.mem_entries[i]->base;
        uint64_t length = memmap.mem_entries[i]->length;
        uint64_t type   = memmap.mem_entries[i]->type;

        if (type == LIMINE_MEMMAP_USABLE) {
            // TODO: why do we stop one short?
            // Also, (base ? base : PAGE_LEN) will keep frame 0 from being put into the free frame list, as we use it as
            // a NULL-like value throughout the kernel.
            phys_mem_free_frame_t *frame = phys_to_frame(base ? base : PAGE_LEN);
            phys_mem_free_frame_t *end   = phys_to_frame(base + length) - 1;
            while (frame < end) {
                if (frame->flags == 0) {
                    frame->flags = FRAME_FLAG_USABLE;

                    if (prev_free_frame) {
                        frame->prev_free           = encode_struct_frame_ptr(prev_free_frame);
                        prev_free_frame->next_free = encode_struct_frame_ptr(frame);
                    } else {
                        printf("Next frame %p, prev: %p\n", frame, frame->prev_free);
                        if (!phys_mem_frame_map_next_free) phys_mem_frame_map_next_free = frame;
                    }

                    prev_free_frame = frame;
                }
                frame++;
            }
        }
    }

    printf("Physical memory frame map linked list setup complete.\n");

    printf("Physical memory map setup complete. Last frame addr: %p; next free frame: %p, next free frame prev/next: "
           "%p %p\n",
           prev_free_frame, phys_mem_frame_map_next_free, phys_mem_frame_map_next_free->prev_free,
           phys_mem_frame_map_next_free->next_free);
}

void detect_memory(struct limine_memmap_response *memmap_response) {
    if (!hhdm_request.response) {
        // Error!
        printf("Couldn't get HHDM offset.\n");
    } else {
        HHDM_OFFSET = hhdm_request.response->offset;
    }

    if (!paging_mode_request.response) {
        // Error!
        printf("Couldn't get paging mode.\n");
    } else {
        PAGING_MODE = paging_mode_request.response->mode;
    }

    TSS_STACK_ADDR         = 0xFFFF8E0000000000;
    KERNEL_HEAP_START_ADDR = 0xFFFFA00000000000;
}

// TODO: can we make parts of these frames atomic instead, allowing us to avoid locking the entire PMM?
static mutex phys_mem_lock = MUTEX_INIT;

// PMM doesn't need to be locked
uint32_t phys_mem_ref_frame(phys_mem_free_frame_t *frame) {
    uint32_t refcnt = (frame->flags & ~FRAME_FLAG_USABLE);

    if (++refcnt >> 23) {
        printf("Somehow the refcnt on frame %p will be too big. Panic!\n", frame);
        panic("phys_mem_ref_frame: refcnt out of range!\n");
    }

    frame->flags &= FRAME_FLAG_USABLE;
    frame->flags |= refcnt;

    return refcnt;
}

// PMM doesn't need to be locked
// TODO: add to free frame list
uint32_t phys_mem_unref_frame(phys_mem_free_frame_t *frame) {
    uint32_t refcnt = (frame->flags & ~FRAME_FLAG_USABLE);

    if (refcnt == 0) {
        kout(KERNEL_PANIC, "phys_mem_unref_frame(): frame at phys %p (frame %p) has no references\n", frame_to_phys(frame), frame);
    }

    return --(frame->flags);
}

phys_mem_free_frame_t *fm2 = NULL;

physptr_t find_next_free_frame() {
    mutex_lock(&phys_mem_lock);

    phys_mem_free_frame_t *frame = phys_mem_frame_map_next_free;

    if ((!frame) || frame >= (phys_mem_frame_map + phys_mem_frame_map_size)) {
        printf("No free frames! Last one: %p.\n", fm2);
        mutex_unlock(&phys_mem_lock);
        return 0;
        // hcf();
    }
    fm2 = frame;

    if (!(frame->flags & FRAME_FLAG_USABLE)) {
        printf("Unusable frame (virt address %p) listed in memory map. This is likely due to corruption. Halt!\n",
               frame);
        hcf();
    }

    if (frame->flags & ~FRAME_FLAG_USABLE) {
        printf("The next free frame is already referenced! Halt!\n");
        hcf();
    }

    phys_mem_ref_frame(frame);

    phys_mem_frame_map_next_free = decode_struct_frame_ptr(frame->next_free);
    if (!frame->next_free) {
        phys_mem_frame_map_next_free = NULL;
    }

    // printf("%p -> %p -> %p\n", 0xFFFF800000000000, encode_struct_frame_ptr(0xFFFF800000000000),
    // decode_struct_frame_ptr(encode_struct_frame_ptr(0xFFFF800000000000)));
    // printf("frame %p, frame encoded %p, frame next %p, frame next decoded %p\n", frame,
    // encode_struct_frame_ptr((uint64_t)frame), frame->next_free, decode_struct_frame_ptr((uint64_t)frame->next_free));
    if (phys_mem_frame_map_next_free) phys_mem_frame_map_next_free->prev_free = 0;

    if (frame->prev_free) {
        kout(KERNEL_PANIC, "The first free frame has prev_free set. This shouldn't happen! Frame: %p, "
               "prev: %p, undecoded prev %p, next %p, undecoded next %p\n",
               frame, decode_struct_frame_ptr(frame->prev_free), frame->prev_free,
               decode_struct_frame_ptr(frame->next_free), frame->next_free);
    }

    // These are kept at zero for non-free frames so we don't have to manage them.
    frame->next_free = 0;
    frame->prev_free = 0;

    mutex_unlock(&phys_mem_lock);

    return frame_to_phys(frame);
}