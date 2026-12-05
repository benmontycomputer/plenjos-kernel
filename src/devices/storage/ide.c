#include "ide.h"

#ifdef __KERNEL_SUPPORT_DEV_STORAGE_IDE

# include "arch/x86_64/apic/apic.h"
# include "arch/x86_64/irq.h"
# include "devices/io/ports.h"
# include "kernel.h"
# include "lib/lock.h"
# include "lib/stdio.h"
# include "lib/string.h"
# include "mbr.h"
# include "memory/kmalloc.h"
# include "timer/timer.h"

# ifdef __KERNEL_SUPPORT_DEV_STORAGE_ATA
#  include "devices/storage/ata/ata.h"
# endif

# ifdef __KERNEL_SUPPORT_DEV_PCI
#  include "devices/pci/pci.h"
# endif

# include <stdatomic.h>
# include <stdbool.h>
# include <stdint.h>

// https://wiki.osdev.org/ATA_PIO_Mode

// TODO: some of this might not work on real hardware, as QEMU is much more lenient on delays/timings between commands.
// However, I also don't own any IDE hardware to test on.

struct ide_device legacy_ide_devices[4]   = { 0 }; // Primary master, primary slave, secondary master, secondary slave
struct ide_channel legacy_ide_channels[2] = {
    { .cmd_base    = IDE_PRIMARY_CMD_BASE,
     .ctrl_base   = IDE_PRIMARY_CTRL_BASE,
     .irq_no      = 14,
     .last_status = 0,
     .lock        = EXCL_LOCK_INIT,
     .irq_done    = COMPLETION_INIT,
     .selected    = -1 },
    { .cmd_base    = IDE_SECONDARY_CMD_BASE,
     .ctrl_base   = IDE_SECONDARY_CTRL_BASE,
     .irq_no      = 15,
     .last_status = 0,
     .lock        = EXCL_LOCK_INIT,
     .irq_done    = COMPLETION_INIT,
     .selected    = -1 },
};

static void ide_lock_channel(struct ide_channel *channel) {
    excl_lock_acquire(&channel->lock);
}

static void ide_unlock_channel(struct ide_channel *channel) {
    excl_lock_release(&channel->lock);
}

void ide_lock_bus(struct ide_device *dev) {
    if (!dev || !dev->channel) {
        kout(KERNEL_PANIC, "Kernel Programming Error: ide_lock_bus called with NULL device or channel\n");
    }

    ide_lock_channel(dev->channel);
}

void ide_unlock_bus(struct ide_device *dev) {
    if (!dev || !dev->channel) {
        kout(KERNEL_PANIC, "Kernel Programming Error: ide_unlock_bus called with NULL device or channel\n");
    }

    ide_unlock_channel(dev->channel);
}

static enum ata_device_type ide_probe_device(struct ide_channel *channel, int drive_no, struct ide_device *dev) {
    dev->flags = drive_no ? IDE_DEVICE_FLAG_SLAVE : 0;

    enum ata_device_type type;
    uint8_t status
        = inb(channel->cmd_base + ATA_REG_STATUS); // Check for floating bus; must be done at very beginning because
                                                   // writes can cause a floating bus to be at an arbitrary value

    if (status == 0xFF) {
        kout(KERNEL_SEVERE_EXTERNAL_FAULT,
             "ERROR: Floating bus detected on IDE channel (io=%x, ctrl=%x, drive=%d). Abort!\n", channel->cmd_base,
             channel->ctrl_base, drive_no);
        return ATADEV_NONE; // No device present (floating bus)
    }

    /* Select drive */
    outb(channel->cmd_base + ATA_REG_HDDEVSEL, 0xA0 | (drive_no << 4));
    inb(channel->ctrl_base); // 400ns delay
    inb(channel->ctrl_base);
    inb(channel->ctrl_base);
    inb(channel->ctrl_base);

    outb(channel->ctrl_base, 0x02); // nIEN: no interrupts while we poll
    channel->selected = drive_no;

    /* Clear registers */
    outb(channel->cmd_base + ATA_REG_SECCOUNT, 0);
    outb(channel->cmd_base + ATA_REG_LBA0, 0);
    outb(channel->cmd_base + ATA_REG_LBA1, 0);
    outb(channel->cmd_base + ATA_REG_LBA2, 0);

    /* Send IDENTIFY command */
    outb(channel->cmd_base + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);
    kthread_sleep_ms(1); // Wait 1ms for device to respond

    /* Read status */
    status = inb(channel->cmd_base + ATA_REG_STATUS);
    if (status == 0) {
        type = ATADEV_NONE; // No device
        goto ret;
    }

    int st = ata_wait_bsy_read_status(channel->cmd_base);

    if (st < 0) {
        type = ATADEV_NONE; // Timeout waiting for BSY to clear
        goto ret;
    } else {
        status = (uint8_t)st;
    }

    /* Check LBA mid/high */
    uint8_t lba1 = inb(channel->cmd_base + ATA_REG_LBA1);
    uint8_t lba2 = inb(channel->cmd_base + ATA_REG_LBA2);

    if (status & ATA_SR_ERR) {
        // Check for ATAPI device

        if (lba1 == 0x14 && lba2 == 0xEB) {
            type        = ATADEV_PATAPI; // ATAPI device
            dev->flags |= IDE_DEVICE_FLAG_ATAPI;
        } else if (lba1 == 0x69 && lba2 == 0x96) {
            type        = ATADEV_SATAPI; // SATA ATAPI device
            dev->flags |= IDE_DEVICE_FLAG_ATAPI;
        } else {
            type = ATADEV_NONE; // Unknown device
            goto ret;
        }

        // Now, send the IDENTIFY PACKET command (for packet devices)
        outb(channel->cmd_base + ATA_REG_COMMAND, ATA_CMD_IDENTIFY_PACKET);
        kthread_sleep_ms(1); // Wait 1ms for device to respond
    } else {
        if (lba1 == 0 && lba2 == 0) {
            type = ATADEV_PATA; // PATA device
        } else if (lba1 == 0x3C && lba2 == 0xC3) {
            type = ATADEV_SATA; // SATA device
        } else {
            type = ATADEV_NONE; // Unknown device
            goto ret;
        }
    }

    if (ata_wait_drq(channel->cmd_base) != 0) {
        kout(KERNEL_SEVERE_EXTERNAL_FAULT,
             "Error: PATAPI device on IDE channel (io=%x, ctrl=%x, drive=%d) did not set DRQ after IDENTIFY\n",
             channel->cmd_base, channel->ctrl_base, drive_no);
        type = ATADEV_NONE;
        goto ret;
    } else {
        inb(channel->cmd_base + ATA_REG_STATUS); // Clear anything pending
        outb(channel->ctrl_base, 0);             // Interrupts back on

        dev->channel  = channel;
        dev->drive_no = drive_no;
        dev->type     = type;

        // Read IDENTIFY data
        for (int i = 0; i < 256; i++) {
            dev->identify_raw[i] = inw(channel->cmd_base + ATA_REG_DATA);
        }

        if (dev->flags & IDE_DEVICE_FLAG_ATAPI) {
            // ATAPI device
            int res = atapi_parse_identify(dev);

            if (res != 0) {
                kout(
                    KERNEL_SEVERE_EXTERNAL_FAULT,
                    "Error: could not parse IDENTIFY data for ATAPI device on IDE channel (io=%x, ctrl=%x, drive=%d)\n",
                    channel->cmd_base, channel->ctrl_base, drive_no);
                type = ATADEV_NONE;
                goto ret;
            }
        } else {
            // ATA device
            int res = ata_parse_identify(dev);
            if (res != 0) {
                kout(KERNEL_SEVERE_EXTERNAL_FAULT,
                     "Error: could not parse IDENTIFY data for ATA device on IDE channel (io=%x, ctrl=%x, drive=%d)\n",
                     channel->cmd_base, channel->ctrl_base, drive_no);
                type = ATADEV_NONE;
                goto ret;
            }
        }
    }

    uint64_t size_out      = dev->numsectors * dev->logical_sector_size;
    const char *size_label = "B";
    if (size_out >= 8192) {
        size_out   /= 1024;
        size_label  = "KiB";
    }
    if (size_out >= 8192) {
        size_out   /= 1024;
        size_label  = "MiB";
    }
    if (size_out >= 8192) {
        size_out   /= 1024;
        size_label  = "GiB";
    }

    const char *type_str = type == ATADEV_PATA     ? "PATA"
                           : type == ATADEV_SATA   ? "SATA"
                           : type == ATADEV_PATAPI ? "PATAPI"
                           : type == ATADEV_SATAPI ? "SATAPI"
                                                   : "Unknown";

    kout(KERNEL_INFO,
         "Found %s IDE device, size %lu%s on IDE channel (io=%x, ctrl=%x, drive=%d). Sector size: %u bytes; %u logical "
         "sectors per physical sector; %p sectors.\n",
         type_str, size_out, size_label, (uint32_t)channel->cmd_base, (uint32_t)channel->ctrl_base, drive_no,
         dev->logical_sector_size, dev->physical_sector_size / dev->logical_sector_size, dev->numsectors);

    dev->flags |= IDE_DEVICE_FLAG_PRESENT;

    drive_read_sectors_func_t read_sectors   = NULL;
    drive_write_sectors_func_t write_sectors = NULL;
    drive_flush_func_t flush                 = NULL;

    switch (type) {
    case ATADEV_PATAPI: {
        read_sectors  = atapi_read_sectors_func;
        write_sectors = NULL; // Not supported
        flush         = NULL; // Not supported
        break;
    }
    case ATADEV_PATA: {
        read_sectors  = pata_read_sectors_func;
        write_sectors = pata_write_sectors_func;
        flush         = pata_flush_func;
        break;
    }
    default: {
        kout(KERNEL_WARN, "WARN: Found unsupported ATA device type %d on IDE channel (io=%x, ctrl=%x, drive=%d)\n",
             type, channel->cmd_base, channel->ctrl_base, drive_no);
        break;
    }
    }

    populate_and_register_drive(&dev->drive, dev->numsectors, dev->logical_sector_size, dev->physical_sector_size,
                                dev->identify.model, "IDE", read_sectors, write_sectors, flush,
                                (uint32_t)channel->irq_no, (void *)dev);
    return type; // Skip the re-enabling interrupts as it's already done

ret:
    inb(channel->cmd_base + ATA_REG_STATUS); // Clear anything pending
    outb(channel->ctrl_base, 0);             // Interrupts back on
    return type;
}

static void ide_irq_routine(registers_t *regs, void *data) {
    struct ide_channel *channel = (struct ide_channel *)data;

    if (!excl_lock_is_locked(&channel->lock)) {
        // Spurious IRQ? Still clear it
        inb(channel->cmd_base + ATA_REG_STATUS);
        apic_send_eoi();
        kout(KERNEL_WARN,
             "KERNEL ERROR/WARN: IDE bus w/ IRQ %d isn't locked, but an IRQ was fired. Spurious IRQ or programming "
             "error?\n",
             (int)channel->irq_no);
        return;
    }

    // Acknowledge IRQ by reading status register
    atomic_store(&channel->last_status, inb(channel->cmd_base + ATA_REG_STATUS));
    complete(&channel->irq_done);

    // Increment IRQ processing count
    if (channel->irq_done.cnt > 1) {
        kout(KERNEL_WARN,
             "KERNEL ERROR/WARN: IDE bus w/ IRQ %d has multiple (%d) IRQs being processed simultaneously. IRQs may be "
             "lost. Are we moving too slowly?\n",
             (int)channel->irq_no, (int)channel->irq_done.cnt);
    }

    apic_send_eoi();
}

void ide_init() {
    // IDE currently only supports legacy channels, not PCI IDE controllers w/ different I/O bases
    irq_register_routine(IDE_PRIMARY_IRQ, ide_irq_routine, &legacy_ide_channels[0]);
    irq_register_routine(IDE_SECONDARY_IRQ, ide_irq_routine, &legacy_ide_channels[1]);

    int master = ide_probe_device(&legacy_ide_channels[0], 0, &legacy_ide_devices[0]);
    int slave  = ide_probe_device(&legacy_ide_channels[0], 1, &legacy_ide_devices[1]);

    if (!(master || slave)) {
        // No device(s) found on primary channel
        kout(KERNEL_INFO, "Unregistering primary IDE IRQ handler\n");
        irq_unregister_routine(IDE_PRIMARY_IRQ);
    }

    master = ide_probe_device(&legacy_ide_channels[1], 0, &legacy_ide_devices[2]);
    slave  = ide_probe_device(&legacy_ide_channels[1], 1, &legacy_ide_devices[3]);
    if (!(master || slave)) {
        // No device(s) found on secondary channel
        kout(KERNEL_INFO, "Unregistering secondary IDE IRQ handler\n");
        irq_unregister_routine(IDE_SECONDARY_IRQ);
    }
}

// This also serves to lock the bus (as long as 0 is returned)
void ide_select_bus(struct ide_device *dev) {
    if (!dev || !dev->channel) {
        kout(KERNEL_PANIC, "Kernel Programming Error: ide_select_bus called with NULL device or channel\n");
    }

    // Valid legacy IDE channel
    ide_lock_bus(dev);

    if (dev->channel->selected != dev->drive_no) {
        outb(dev->channel->cmd_base + ATA_REG_HDDEVSEL, 0xA0 | (dev->drive_no << 4));
        inb(dev->channel->ctrl_base); // 400ns delay
        inb(dev->channel->ctrl_base);
        inb(dev->channel->ctrl_base);
        inb(dev->channel->ctrl_base);

        dev->channel->selected = dev->drive_no;
    }
}

void ide_wait_for_irq(struct ide_device *dev) {
    wait_for_completion(&dev->channel->irq_done);
}

#endif // __KERNEL_SUPPORT_DEV_STORAGE_IDE