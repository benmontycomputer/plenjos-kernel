#ifndef _MM_DEFS
#error "defs.h should not be directly included (use mm.h instead)"
#endif

/* Physical */

#define PHYSICAL_MEMORY_RESERVED         ((unsigned char)0)
#define PHYSICAL_MEMORY_USABLE           ((unsigned char)1)
#define PHYSICAL_MEMORY_ACPI_RECLAIMABLE ((unsigned char)2)
#define PHYSICAL_MEMORY_ACPI_NVS         ((unsigned char)3)
#define PHYSICAL_MEMORY_BADMEMORY        ((unsigned char)4)
#define PHYSICAL_MEMORY_UNKNOWN          ((unsigned char)5)

extern uint64_t PHYS_MEM_USABLE_LENGTH;
extern uint64_t PHYS_MEM_USABLE_START;
extern uint64_t PHYS_MEM_USABLE_END;

extern uint64_t phys_mem_frame_map_size;

#define FRAME_FLAG_USABLE 0x800000
// prev_free and next_free are indices in the frame table
typedef struct {
    frame_t prev_free : PHYS_FRAME_BITS;
    frame_t next_free : PHYS_FRAME_BITS;

    // most significant bit is usable; all others are refcnt
    uint32_t flags : 24;
} __attribute__((packed)) phys_mem_free_frame_t;

extern phys_mem_free_frame_t *phys_mem_frame_map;
extern phys_mem_free_frame_t *phys_mem_frame_map_next_free;

typedef struct {
    size_t mem_entry_count;
    struct limine_memmap_entry **mem_entries;
} kernel_memory_map_t;

extern kernel_memory_map_t memmap;

/* End physical */

/* Paging */

typedef uint64_t pte_t;

// Page flags
#define PAGE_FLAG_PRESENT       0x1
#define PAGE_FLAG_WRITE         0x2
#define PAGE_FLAG_USER          0x4
#define PAGE_FLAG_WRITE_THROUGH 0x008
#define PAGE_FLAG_CACHE_DISABLE 0x010
#define PAGE_FLAG_ACCESSED      0x020
#define PAGE_FLAG_DIRTY         0x040
#define PAGE_FLAG_PS            0x080
#define PAGE_FLAG_OS_AVAILABLE  0xE00
#define PAGE_FLAG_NX            (1ULL << 63)
#define PAGE_PHYS_MASK          0x000FFFFFFFFFF000ULL

#define PAGE_FLAGS_KERNEL_EX (PAGE_FLAG_PRESENT | PAGE_FLAG_WRITE)
#define PAGE_FLAGS_KERNEL    (PAGE_FLAGS_KERNEL | PAGE_FLAG_NX)

extern uint64_t PAGING_MODE;
extern uint64_t HHDM_OFFSET;
extern uint64_t PHYS_MEM_HEAD;

/* End paging */

/* Virtual */

// Virtual address ranges for user mode (lower-half)
#define USER_START_ADDR 0x1000
#define USER_END_ADDR   0x00007FFFFFFFFFFF

// Virtual address ranges for kernel mode (higher-half)
#define KERNEL_START_ADDR 0xFFFF800000001000
#define KERNEL_END_ADDR   0xFFFFFFFFFFFFFFFF

typedef uint8_t vma_flags_t;

#define VMA_RW        0x01
#define VMA_USER      0x02
#define VMA_EXEC      0x04
#define VMA_UC_STRONG 0x08

#define VMA_TYPE_MASK 0x30

#define VMA_TYPE_ANON     0x00 // Ordinary mappings
#define VMA_TYPE_SHM      0x10 // Shared memory mappings
#define VMA_TYPE_FILE     0x20 // File mappings
#define VMA_TYPE_NON_ANON 0x30 // Catch-all for memory that isn't regular, useable memory

// For vmalloc() only
#define VMALLOC_ZERO  0x40 // Automatically set by memmap syscall
#define VMALLOC_FIXED 0x80

extern uint64_t TSS_STACK_ADDR;
extern uint64_t KERNEL_HEAP_START_ADDR;

typedef struct {
    uint64_t cr3; // Must be first

    pte_t *pml4;

    atomic_int ref_cnt;
    rwsem_t lock;

    rbtree_t tree; // For userspace mappings only [0x0 - 0x00007FFFFFFFFFFF]
} mm_t;

typedef struct {
    rbnode_t node;

    ptr_t start;
    ptr_t end;

    mm_t *mm;

    vma_flags_t flags;
    void *backing;

    /**
     * Got this idea from linux; this stores the largest gap of free virtual memory to the left of this area.
     * This will either be the gap between this area and its left child or between
     */
    unsigned long largest_left_gap;
} vm_area_t;

#define SWAP_FRAME_UNMAPPED (~(uint64_t)PAGE_FLAG_PRESENT)

/* End virtual */