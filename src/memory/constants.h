#ifndef _MM_CONSTANTS
#error "constants.h should not be directly included (use mm.h instead)"
#endif

// Virtual address ranges for user mode (lower-half)
#define USER_START_ADDR 0x1000
#define USER_END_ADDR   0x00007FFFFFFFFFFF

// Virtual address ranges for kernel mode (higher-half)
#define KERNEL_START_ADDR 0xFFFF800000001000
#define KERNEL_END_ADDR   0xFFFFFFFFFFFFFFFF

// Physical memory manager
#define PHYSICAL_MEMORY_RESERVED         ((unsigned char)0)
#define PHYSICAL_MEMORY_USABLE           ((unsigned char)1)
#define PHYSICAL_MEMORY_ACPI_RECLAIMABLE ((unsigned char)2)
#define PHYSICAL_MEMORY_ACPI_NVS         ((unsigned char)3)
#define PHYSICAL_MEMORY_BADMEMORY        ((unsigned char)4)
#define PHYSICAL_MEMORY_UNKNOWN          ((unsigned char)5)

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