#pragma once

#include "plenjos/errno.h"
#include "vfs/vfs.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ERR_NO_DRIVER 1
#define ERR_NO_MEM    -ENOMEM

typedef struct device device_t;

// TODO: make this a build option
// For now, we include all device drivers in the kernel build

#define __KERNEL_SUPPORT_DEV_INPUT_KEYBOARD     1
#define __KERNEL_SUPPORT_DEV_INPUT_KEYBOARD_PS2 1
#define __KERNEL_SUPPORT_DEV_USB                1
#define __KERNEL_SUPPORT_DEV_USB_HOST_UHCI      1
#define __KERNEL_SUPPORT_DEV_USB_DEVICE_HID     1

#define __KERNEL_SUPPORT_DEV_PCI         1
#define __KERNEL_SUPPORT_DEV_STORAGE_ATA 1
#define __KERNEL_SUPPORT_DEV_STORAGE_IDE 1

/*
section INPUT_DEVICES:
    option __KERNEL_SUPPORT_DEV_INPUT_KEYBOARD:
        option __KERNEL_SUPPORT_DEV_INPUT_KEYBOARD_PS2

        also requires __KERNEL_SUPPORT_DEV_USB_HID:
            option __KERNEL_SUPPORT_DEV_INPUT_KEYBOARD_USB_HID

section PCI_DEVICES:
    option __KERNEL_SUPPORT_DEV_PCI:
        option __KERNEL_SUPPORT_DEV_PCIe

    option __KERNEL_SUPPORT_DEV_USB:
            option __KERNEL_SUPPORT_DEV_USB_HOST_UHCI
            option __KERNEL_SUPPORT_DEV_USB_HOST_OHCI
            option __KERNEL_SUPPORT_DEV_USB_HOST_EHCI
            option __KERNEL_SUPPORT_DEV_USB_HOST_XHCI

            option __KERNEL_SUPPORT_DEV_USB_DEVICE_HID
            option __KERNEL_SUPPORT_DEV_USB_DEVICE_MASS_STORAGE

section STORAGE_DEVICES:
    option __KERNEL_SUPPORT_DEV_STORAGE_ATA:
        option __KERNEL_SUPPORT_DEV_STORAGE_IDE
        option __KERNEL_SUPPORT_DEV_STORAGE_SATA_AHCI
*/

/**
 * Basic device structure:
 *
 * Every device has exactly one physical path under /sys and as many virtual paths under /dev as it wants.
 * The physical path could be something like /sys/pci/0000:00
 *
 * All base device types and flags are defined in headers, regardless of whether build support is enabled.
 */

typedef struct device_id {
    int unused;
} device_id_t;

struct device {
    device_t *parent;
};

#define ENDPOINT_DRIVER_FLAG_BLOCK 0x01 // Bit 0: 0 = character device, 1 = block device

typedef struct endpoint_driver {
    vfs_read_func_t read;
    vfs_write_func_t write;
    vfs_seek_func_t seek;
    vfs_close_func_t close;

    uint64_t major;
    uint16_t flags;
} endpoint_driver_t;

typedef struct endpoint {
    char name[NAME_MAX + 1];

    dev_t dev; // major and minor
    device_t *hw_dev;
    endpoint_driver_t *driver;
    void *func_args;
} endpoint_t;

inline bool is_block_endpoint(endpoint_t *endpoint) {
    return (endpoint->driver->flags & ENDPOINT_DRIVER_FLAG_BLOCK) != 0;
}

inline bool is_char_endpoint(endpoint_t *endpoint) {
    return (endpoint->driver->flags & ENDPOINT_DRIVER_FLAG_BLOCK) == 0;
}

endpoint_t *devfs_get_endpoint_from_handle(vfs_handle_t *handle);

typedef enum {
    BUS_CLASS_PCI,
    BUS_CLASS_USB,
    BUS_CLASS_IDE,
    BUS_CLASS_PS2,
    BUS_CLASS_PLATFORM, // This class is for things like the RTC, PS/2 controller, etc.
    BUS_CLASS_SATA,
    BUS_CLASS_OTHER
} bus_base_class_t;

typedef enum { DEVICE_CLASS_CONTROLLER, DEVICE_CLASS_ } device_class_t;

void mount_devfs(void);

int device_manager_init(void);
endpoint_t *register_device_endpoint(char *name, endpoint_driver_t *driver, uint64_t minor, device_t *hw_dev,
                                     void *func_args);