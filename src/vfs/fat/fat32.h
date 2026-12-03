#pragma once

#include "devices/storage/drive.h"
#include "lib/sync.h"
#include "vfs/fat/fat.h"

#include <stddef.h>
#include <stdint.h>

#define FAT_ATTR_LONG_NAME 0x0F
#define FAT_ATTR_DIRECTORY 0x10
#define FAT_ATTR_READ_ONLY 0x01
#define FAT_ATTR_VOLUME_ID 0x08

#define FAT32_LFN_MAX_ORDER 20

struct fat32_boot_sector {
    struct fat_boot_sector_generic generic;

    // FAT32 specific
    uint32_t fat_size_32;
    uint16_t ext_flags;
    uint16_t fs_version;
    uint32_t root_cluster;
    uint16_t fs_info; // Sector number of FSInfo structure
    uint16_t backup_boot_sector;
    uint8_t reserved[12];
    uint8_t drive_number;
    uint8_t reserved1;
    uint8_t boot_signature; // Must be 0x28 or 0x29
    uint32_t volume_id;
    char volume_label[11];
    char fs_type[8];

    // Bytes 90-509
    char reserved2[420];

    // Signature
    uint16_t boot_sector_signature; // 0xAA55
} __attribute__((packed));

#define FAT32_LEAD_SIGNATURE 0x41615252
struct fat32_fsinfo {
    uint32_t lead_signature; // 0x41615252
    uint8_t reserved1[480];
    uint32_t struct_signature;   // 0x61417272
    uint32_t free_cluster_count; // Number of free clusters; 0xFFFFFFFF if unknown
    uint32_t next_free_cluster;  // Cluster number of the next free cluster; 0xFFFFFFFF if unknown
    uint8_t reserved2[12];
    uint32_t trail_signature; // 0xAA550000
} __attribute__((packed));

struct fat32_directory_entry {
    char name[11];
    uint8_t attr;
    uint8_t nt_reserved;
    uint8_t creation_time_tenths;
    uint16_t creation_time;
    uint16_t creation_date;
    uint16_t last_access_date;
    uint16_t first_cluster_high;
    uint16_t write_time;
    uint16_t write_date;
    uint16_t first_cluster_low;
    uint32_t file_size;
} __attribute__((packed));

struct fat32_long_directory_entry {
    uint8_t order;
    uint16_t name1[5];
    uint8_t attr;
    uint8_t type;
    uint8_t checksum;
    uint16_t name2[6];
    uint16_t first_cluster_low; // Always 0 for LFN entries
    uint16_t name3[2];
} __attribute__((packed));

struct filesystem_fat32 {
    DRIVE_t *drive;
    partition_t *partition;
    uint32_t partition_start_lba;

    uint8_t read_status; // Bit 0 = boot sector read, bit 1 = FSInfo read
    union {
        struct fat32_boot_sector boot_sector;
        struct fat_boot_sector boot_sector_raw;
    };
    uint32_t factor; // (size of drive sector) / (size of FAT sector)
    struct fat32_fsinfo fsinfo;
    uint32_t fat_start_lba;
    uint32_t cluster_heap_start_lba;
    uint32_t sectors_per_fat;
    uint32_t total_sectors;
    uint32_t total_clusters;

    // One-sector cache of the FAT, protected by lock
    uint8_t *fat_cache;        // One FAT sector in size
    uint32_t fat_cache_sector; // The sector held in fat_cache, or 0 if none (sector 0 is never part of the FAT)

    uid_t mount_uid;
    gid_t mount_gid;
    mode_t mount_umask;
    bool exec;

    // TODO:
    /**
     * At some point, this should become an rwsem, but that is only useful once fs caching is implemented. Additionally,
     * before switching this to rwsem, each vfs_handle_t needs its own lock to protect its position, etc.
     */
    excl_lock_t lock;
};

typedef struct vfs_fat32_cache_node_data {
    struct filesystem_fat32 *fs;
    struct fat32_directory_entry *dir_entry; // This will need to be changed when/if long entry support is added
    uint32_t cluster;
    uint32_t offset;
    uint64_t generation; // Invalidates handles' current_cluster if a file shrinks
} __attribute__((packed)) vfs_fat32_cache_node_data_t;

typedef struct vfs_fat32_handle_instance_data {
    uint64_t current_cluster; // Current extent location being read (lba offset)
    uint64_t pos_in_cluster;  // Offset within current extent
    uint64_t seek_pos;
    uint64_t generation;
} __attribute__((packed)) vfs_fat32_handle_instance_data_t;

int fat32_setup(struct filesystem_fat32 *fs, partition_t *partition);
int fat32_mount(struct filesystem_fat32 *fs, fscache_node_t *mount_node);