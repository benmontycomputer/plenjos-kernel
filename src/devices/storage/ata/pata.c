#include "pata.h"

#include "ata.h"
#include "devices/io/ports.h"
#include "devices/storage/drive.h"
#include "devices/storage/ide.h"
#include "kernel.h"
#include "lib/stdio.h"

#include <stdatomic.h>
#include <stdint.h>

static inline int pata_flush_nolock(struct ide_device *dev) {
    outb(dev->channel->cmd_base + ATA_REG_COMMAND, ATA_CMD_FLUSH_CACHE_EXT);
    ide_wait_for_irq(dev);
    if (atomic_load_explicit(&dev->channel->last_status, memory_order_acquire) & (ATA_SR_ERR | ATA_SR_DF)) {
        return -EIO;
    }
    return 0;
}

static inline ssize_t pata_sectors_func(DRIVE_t *drive, uint64_t lba, size_t sectors, void *buffer, bool is_write, bool flush) {
    struct ide_device *dev = (struct ide_device *)drive->internal_data;

    if (lba + sectors > drive->numsectors || lba + sectors < lba) {
        // (lba + sectors < lba) will trigger if (lba + sectors) overflows
        kout(KERNEL_SEVERE_EXTERNAL_FAULT,
             "pata_sectors_func(): lba %p + sectors %p > drive->numsectors %p or overflows! "
             "(probably a bug in a filesystem driver)\n",
             lba, sectors, drive->numsectors);
        return -EIO;
    }

    if (!dev) {
        kout(KERNEL_PANIC, "Error: DRIVE internal_data is NULL in pata_sectors_func\n");
        return -EIO; // Not reachable. Also, don't goto cleanup as we haven't locked the bus yet.
    }

    if (sectors == 0) {
        return 0; // Don't goto cleanup as we haven't locked the bus yet.
    }

    // Lock bus
    ide_select_bus(dev);
    size_t total_bytes = 0;
    int res            = 0;

    outb(dev->channel->cmd_base + ATA_REG_HDDEVSEL, 0x40 | (dev->drive_no << 4));
    inb(dev->channel->ctrl_base); // 400ns delay
    inb(dev->channel->ctrl_base);
    inb(dev->channel->ctrl_base);
    inb(dev->channel->ctrl_base);

    uint32_t bytes_per_sector = drive->logical_sector_size;
    if (bytes_per_sector % 2) {
        kout(KERNEL_PANIC, "pata_sectors_func(): somehow, bytes_per_sector is odd!\n");
        res = -EIO;
        goto cleanup;
    }
    uint32_t words_per_sector = bytes_per_sector / 2;

    while (sectors > 0) {
        uint32_t sector_count = sectors > 0x10000 ? 0x10000 : (uint32_t)sectors;

        // Send command with LBA and sector count
        outb(dev->channel->cmd_base + ATA_REG_SECCOUNT, (uint8_t)((sector_count >> 8) & 0xFF));
        outb(dev->channel->cmd_base + ATA_REG_LBA0, (uint8_t)((lba >> 24) & 0xFF));
        outb(dev->channel->cmd_base + ATA_REG_LBA1, (uint8_t)((lba >> 32) & 0xFF));
        outb(dev->channel->cmd_base + ATA_REG_LBA2, (uint8_t)((lba >> 40) & 0xFF));

        // Send lower half of data
        outb(dev->channel->cmd_base + ATA_REG_SECCOUNT, (uint8_t)(sector_count & 0xFF));
        outb(dev->channel->cmd_base + ATA_REG_LBA0, (uint8_t)(lba & 0xFF));
        outb(dev->channel->cmd_base + ATA_REG_LBA1, (uint8_t)((lba >> 8) & 0xFF));
        outb(dev->channel->cmd_base + ATA_REG_LBA2, (uint8_t)((lba >> 16) & 0xFF));

        if (is_write) {
            outb(dev->channel->cmd_base + ATA_REG_COMMAND, ATA_CMD_WRITE_SECTORS_EXT);
        } else {
            outb(dev->channel->cmd_base + ATA_REG_COMMAND, ATA_CMD_READ_SECTORS_EXT);
        }
        inb(dev->channel->ctrl_base); // 400ns delay
        inb(dev->channel->ctrl_base);
        inb(dev->channel->ctrl_base);
        inb(dev->channel->ctrl_base);

        // The drive doesn't interrupt before being ready for the first sector of a write, so poll instead:
        if (is_write
            && (ata_wait_bsy_read_status(dev->channel->cmd_base) < 0 || ata_wait_drq(dev->channel->cmd_base) != 0)) {
            res = -EIO;
            goto cleanup;
        }

        uint32_t sectors_done = 0;
        while (sectors_done < sector_count) {
            if (is_write) {
                outsw_rep(dev->channel->cmd_base + ATA_REG_DATA, (const void *)buffer, words_per_sector);
            }

            // For read, this indicates sector is ready; for write, this indicates drive has taken the sector
            ide_wait_for_irq(dev);

            uint8_t status = atomic_load_explicit(&dev->channel->last_status, memory_order_acquire);

            // DRQ is clear after the last sector of a write; we only need it if we are reading or if there are more
            // sectors to be written
            bool need_drq = !is_write || sectors_done + 1 < sector_count;
            if ((status & (ATA_SR_ERR | ATA_SR_DF | ATA_SR_BSY)) || (need_drq && !(status & ATA_SR_DRQ))) {
                kout(KERNEL_EXTERNAL_FAULT, "pata_sectors_func(): transfer failed with status %x\n", status);
                res = -EIO;
                goto cleanup;
            }

            // Read data
            if (!is_write) {
                insw_rep(dev->channel->cmd_base + ATA_REG_DATA, buffer, words_per_sector);
            }

            buffer = (uint8_t *)buffer + bytes_per_sector;
            sectors_done++;
            total_bytes += bytes_per_sector;
        }

        sectors -= sector_count;
        lba     += sector_count;
    }

    if (is_write && flush) {
        res = pata_flush_nolock(dev);
        if (res) goto cleanup;
    }

cleanup:
    ide_unlock_bus(dev);

    if (res) {
        return (ssize_t)res;
    }
    return (ssize_t)total_bytes;
}

ssize_t pata_read_sectors_func(DRIVE_t *drive, uint64_t lba, size_t sectors, void *buffer) {
    return pata_sectors_func(drive, lba, sectors, buffer, false, false);
}

ssize_t pata_write_sectors_func(DRIVE_t *drive, uint64_t lba, size_t sectors, const void *buffer, bool flush) {
    return pata_sectors_func(drive, lba, sectors, (void *)buffer, true, flush);
}

int pata_flush_func(DRIVE_t *drive) {
    struct ide_device *dev = (struct ide_device *)drive->internal_data;
    if (!dev) {
        kout(KERNEL_PANIC, "Error: DRIVE internal_data is NULL in pata_sectors_func\n");
        return -EIO; // Not reachable. Also, don't goto cleanup as we haven't locked the bus yet.
    }

    // Lock bus
    ide_select_bus(dev);
    int res = pata_flush_nolock(dev);
    ide_unlock_bus(dev);

    return res;
}