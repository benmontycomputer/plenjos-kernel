#include "uhci.h"

#ifdef __KERNEL_SUPPORT_DEV_USB_HOST_UHCI

# include "arch/x86_64/apic/apic.h"
# include "arch/x86_64/common.h"
# include "arch/x86_64/irq.h"
# include "devices/io/ports.h"
# include "kernel.h"
# include "lib/stdio.h"
# include "memory/kmalloc.h"
# include "memory/mm.h"
# include "timer/pit.h"
# include "timer/timer.h"

# define UHCI_CALLBACK_DEAD ((void (*)(struct uhci_pending *))1ULL)

# define UHCI_TD_HEADER(pid, dev_addr, ep_num, data_toggle, max_len)                                           \
     (((pid) & 0xFF) | (((dev_addr) & 0x7F) << 8) | (((ep_num) & 0x0F) << 15) | (((data_toggle) & 0x01) << 19) \
      | (((max_len - 1) & 0x7FF) << 21))

static inline void uhci_write_register(uhci_controller_t *controller, uint16_t reg_offset, uint16_t value) {
    outw(controller->io_base + reg_offset, value);
}

static inline uint16_t uhci_read_register(uhci_controller_t *controller, uint16_t reg_offset) {
    return inw(controller->io_base + reg_offset);
}

static inline void uhci_set_register_bits(uhci_controller_t *controller, uint16_t reg_offset, uint16_t bits) {
    uint16_t reg  = uhci_read_register(controller, reg_offset);
    reg          |= bits;
    uhci_write_register(controller, reg_offset, reg);
}

static inline void uhci_clear_register_bits(uhci_controller_t *controller, uint16_t reg_offset, uint16_t bits) {
    uint16_t reg  = uhci_read_register(controller, reg_offset);
    reg          &= ~bits;
    uhci_write_register(controller, reg_offset, reg);
}

/* TODO: consider using mass-allocated blocks instead of individual kmalloc_heap calls */
static void *uhci_alloc_td() {
    void *td = kmalloc_heap(sizeof(struct uhci_td));
    if (td && !get_physaddr32((uint64_t)td, kernel_mm)) {
        printf("ERROR: uhci: couldn't allocate td below 4G.\n");
        kfree_heap(td); /* Don't need to check for td == NULL because we know td >> 32 is non-zero */
        return NULL;
    }
    if (td) {
        memset(td, 0, sizeof(struct uhci_td));
    }
    return td;
}

static void *uhci_alloc_qh() {
    void *qh = kmalloc_heap(sizeof(struct uhci_qh));
    if (qh && !get_physaddr32((uint64_t)qh, kernel_mm)) {
        printf("ERROR: uhci: couldn't allocate qh below 4G.\n");
        kfree_heap(qh); /* Don't need to check for qh == NULL because we know qh >> 32 is non-zero */
        return NULL;
    }
    if (qh) {
        memset(qh, 0, sizeof(struct uhci_qh));
    }
    return qh;
}

static void uhci_free_td(void *td) {
    kfree_heap(td);
}

static void uhci_free_qh(void *qh) {
    kfree_heap(qh);
}

static void uhci_free_td_chain(struct uhci_td *td_start) {
    struct uhci_td *td_curr = td_start;

    while (td_curr) {
        struct uhci_td *td_next = NULL;
        if (td_curr->next_td.terminate == 0) {
            uint32_t next_td_phys = td_curr->next_td.ptr << 4;
            td_next               = (struct uhci_td *)phys_to_virt((physptr_t)next_td_phys);
        }

        uhci_free_td(td_curr);
        td_curr = td_next;
    }
}

static inline int link_td(struct uhci_td *prev, struct uhci_td *next) {
    uint32_t phys = get_physaddr32((uint64_t)next, kernel_mm);

    if (phys == 0) {
        return -1;
    }

    prev->next_td.ptr         = phys >> 4;
    prev->next_td.terminate   = 0;
    prev->next_td.depth_first = 0;
    prev->next_td.type        = 0;
    prev->data_next           = (uint64_t)next;

    return 0;
}

// TODO: timeout
static int uhci_insert_qh_and_wait_td(uhci_controller_t *controller, struct uhci_qh *qh, struct uhci_td *first_td,
                                      uint32_t timeout_ms) {
    /* Don't need to lock QH from the UHCI controller; only protect from other kernel processes */
    bool _i = irq_save();
    mutex_lock(&controller->qh_lock);

    struct uhci_pending **slot = &controller->pending_transfers;
    while (*slot) {
        slot = &(*slot)->next;
    }

    struct uhci_pending transfer = { .done = COMPLETION_INIT, .first_td = first_td, .next = NULL };
    *slot                        = &transfer;

    qh->horiz_link_ptr = controller->qh_1ms.horiz_link_ptr;

    controller->qh_1ms.horiz_link_ptr
        = (struct uhci_frame_list_entry) { .enable   = 0,
                                           .ptr      = get_physaddr32((uint64_t)qh, kernel_mm) >> 4,
                                           .type     = UHCI_FRAME_LIST_ENTRY_TYPE_QH,
                                           .reserved = 0 };

    mutex_unlock(&controller->qh_lock);
    irq_restore(_i);

    wait_for_completion(&transfer.done);

    return transfer.result;
}

static struct uhci_pending *uhci_insert_periodic_qh(uhci_controller_t *controller, struct uhci_qh *qh,
                                                    struct uhci_td *td, void (*callback)(struct uhci_pending *p),
                                                    void *callback_data, uint8_t interval) {
    struct uhci_pending *transfer = kmalloc_heap(sizeof(struct uhci_pending));
    if (!transfer) {
        kout(KERNEL_WARN, "OOM: uhci_insert_periodic_qh(): kmalloc_heap() for transfer failed\n");
        return NULL;
    }
    *transfer = (struct uhci_pending) {
        .done     = COMPLETION_INIT,
        .first_td = td,
        .next     = NULL,
        .callback = callback,
        .arg      = callback_data,
        .qh       = qh,
    };

    /* Don't need to lock QH from the UHCI controller; only protect from other kernel processes */
    bool _i = irq_save();
    mutex_lock(&controller->qh_lock);

    struct uhci_pending **slot = &controller->pending_transfers;
    while (*slot) {
        slot = &(*slot)->next;
    }
    *slot = transfer;

    struct uhci_frame_list_entry entry = {
        .enable   = 0,
        .ptr      = get_physaddr32((uint64_t)qh, kernel_mm) >> 4,
        .type     = UHCI_FRAME_LIST_ENTRY_TYPE_QH,
        .reserved = 0,
    };

    if (interval < 2) {
        qh->horiz_link_ptr                = controller->qh_1ms.horiz_link_ptr;
        controller->qh_1ms.horiz_link_ptr = entry;
    } else if (interval < 4) {
        qh->horiz_link_ptr                = controller->qh_2ms.horiz_link_ptr;
        controller->qh_2ms.horiz_link_ptr = entry;
    } else if (interval < 8) {
        qh->horiz_link_ptr                = controller->qh_4ms.horiz_link_ptr;
        controller->qh_4ms.horiz_link_ptr = entry;
    } else if (interval < 16) {
        qh->horiz_link_ptr                = controller->qh_8ms.horiz_link_ptr;
        controller->qh_8ms.horiz_link_ptr = entry;
    } else if (interval < 32) {
        qh->horiz_link_ptr                 = controller->qh_16ms.horiz_link_ptr;
        controller->qh_16ms.horiz_link_ptr = entry;
    } else {
        qh->horiz_link_ptr                 = controller->qh_32ms.horiz_link_ptr;
        controller->qh_32ms.horiz_link_ptr = entry;
    }

    mutex_unlock(&controller->qh_lock);
    irq_restore(_i);

    return transfer;
}

/* All TDs in the chain *should* be done before this function. If not, the driver shouldn't break, but uhci_wait_td()
 * might cause this function to take a decent amount of time as it has to wait for the timeout for each incomplete TD.
 * This function does NOT free the QH or TDs.
 */
static void uhci_remove_qh(uhci_controller_t *controller, struct uhci_qh *qh) {
    /* Protect QH from other kernel processes */
    int ints = are_interrupts_enabled();
    if (ints) {
        asm volatile("cli");
    }
    mutex_lock(&controller->qh_lock);

    /* Ensure controller doesn't execute any more TDs in this chain (everything should already be inactive before this
     * function is called, but this is just to be safe) */
    for (struct uhci_td *td = (struct uhci_td *)qh->data_first_td; td; td = (struct uhci_td *)td->data_next) {
        td->next_td.terminate = 1;
        td->next_td.ptr       = 0;
    }

    uint32_t qh_phys                            = get_physaddr32((uint64_t)qh, kernel_mm);
    volatile struct uhci_frame_list_entry *link = &controller->qh_32ms.horiz_link_ptr;
    while (!link->enable) {
        if (((uint32_t)link->ptr << 4) == qh_phys) {
            *link = qh->horiz_link_ptr; /* splice it out */
            break;
        }
        link = &((struct uhci_qh *)phys_to_virt((uint64_t)link->ptr << 4))->horiz_link_ptr;
    }

    mutex_unlock(&controller->qh_lock);
    if (ints) {
        asm volatile("sti");
    }
    kthread_sleep_ms(2);
}

static int uhci_next_dev_address(uhci_controller_t *controller) {
    int res = -1;

    int ints = are_interrupts_enabled();
    if (ints) {
        asm volatile("cli");
    }
    mutex_lock(&controller->dev_addresses_lock);

    for (int i = 0; i < 127; i++) {
        if (!controller->dev_addresses[i]) {
            controller->dev_addresses[i] = 1;
            res                          = i + 1;
            break;
        }
    }

    if (res < 0) {
        printf("ERROR: uhci_next_dev_address: couldn't allocate device address.\n");
    }

    mutex_unlock(&controller->dev_addresses_lock);
    if (ints) {
        asm volatile("sti");
    }

    return res;
}

static void uhci_free_dev_address(uhci_controller_t *controller, uint8_t addr) {
    if (addr > 127 || addr < 1) {
        printf("ERROR: uhci_free_dev_address: invalid device address %d.\n", addr);
        return;
    }

    int ints = are_interrupts_enabled();
    if (ints) {
        asm volatile("cli");
    }
    mutex_lock(&controller->dev_addresses_lock);

    if (!controller->dev_addresses[addr - 1]) {
        printf("WARN: uhci_free_dev_address: device address %d was not taken.\n", addr);
    }
    controller->dev_addresses[addr - 1] = 1;

    mutex_unlock(&controller->dev_addresses_lock);
    if (ints) {
        asm volatile("sti");
    }
}

static int uhci_control_transfer(uhci_controller_t *controller, uint8_t device_address, uint8_t ep0_max_packet,
                                 bool low_speed, const uint8_t *setup_data /* 8 bytes; physaddr must be sub-4G */,
                                 uint8_t *data_buffer, size_t data_length, bool data_in, uint32_t timeout_ms) {
    int res = 0;

    if (low_speed && ep0_max_packet > 8) {
        kout(KERNEL_WARN,
             "uhci_control_transfer(): capping ep0_max_packet to 8 (old val %u) because this is a low-speed device\n",
             ep0_max_packet);
        ep0_max_packet = 8;
    }

    if (timeout_ms == 0) timeout_ms = UHCI_DEFAULT_CONTROL_TIMEOUT;

    if (ep0_max_packet == 0) {
        printf("ERROR: uhci_control_transfer: ep0_max_packet is zero!\n");
        return -EINVAL;
    }

    /* Setup packet */
    struct uhci_qh *qh = uhci_alloc_qh();
    if (!qh) {
        printf("uhci: ERROR: failed to allocate QH for control transfer setup stage.\n");
        return -1;
    }

    struct uhci_td *setup_td = uhci_alloc_td();
    if (!setup_td) {
        printf("uhci: ERROR: failed to allocate TD for control transfer setup stage.\n");
        uhci_free_qh(qh);
        return -1;
    }

    qh->data_first_td = (uint64_t)setup_td;

    setup_td->next_td.terminate = 1;
    setup_td->packet_header     = UHCI_TD_HEADER(UHCI_TD_PID_SETUP, device_address, 0, 0, 8);
    setup_td->status            = UHCI_TD_ACTIVE | (3u << 27) | (low_speed ? UHCI_TD_LS : 0);
    setup_td->buffer_pointer    = get_physaddr32((physptr_t)setup_data, kernel_mm);
    if (setup_td->buffer_pointer == 0) {
        printf("uhci: ERROR: setup_data physaddr is NULL or above 4GB limit for UHCI.\n");
        uhci_free_td(setup_td);
        uhci_free_qh(qh);
        return -1;
    }

    qh->horiz_link_ptr.enable = 1;

    qh->element_link_ptr.enable = 0;
    qh->element_link_ptr.type   = UHCI_FRAME_LIST_ENTRY_TYPE_TD;
    qh->element_link_ptr.ptr    = (get_physaddr32((uint64_t)setup_td, kernel_mm)) >> 4;

    /* Data */
    struct uhci_td *prev = setup_td;
    if (data_length > 0) {
        if (!data_buffer) {
            printf("ERROR: uhci_control_transfer: data_length > 0 but data_buffer is NULL. Not transferring.\n");
            res = -EINVAL;
            goto cleanup;
        }

        size_t off = 0;
        int toggle = 1;

        while (off < data_length) {
            size_t pkt_len = min(data_length - off, ep0_max_packet);

            struct uhci_td *td_next = uhci_alloc_td();
            if (!td_next) {
                printf("ERROR: uhci_control_transfer: couldn't allocate transfer descriptor.\n");
                res = -ENOMEM;
                goto cleanup;
            }

            link_td(prev, td_next);

            td_next->next_td.terminate = 1;
            td_next->packet_header
                = UHCI_TD_HEADER(data_in ? UHCI_TD_PID_IN : UHCI_TD_PID_OUT, device_address, 0, toggle, pkt_len);
            td_next->status = UHCI_TD_ACTIVE | UHCI_TD_SPD | (3u << 27) | (low_speed ? UHCI_TD_LS : 0);

            td_next->buffer_pointer = get_physaddr32((uint64_t)data_buffer + off, kernel_mm);
            if (td_next->buffer_pointer == 0) {
                printf("ERROR: uhci_control_transfer: buffer pointer is NULL or above-4G (data_buffer=%p, off=%p).\n",
                       (void *)data_buffer, (void *)off);
                res = -EINVAL;
                goto cleanup;
            }

            prev = td_next;

            off    += pkt_len;
            toggle ^= 1;
        }
    }

    /* Status packet (for interrupt) */
    struct uhci_td *status_td = uhci_alloc_td();
    if (!status_td) {
        printf("ERROR: uhci_control_transfer: couldn't allocate transfer descriptor.\n");
        res = -ENOMEM;
        goto cleanup;
    }

    link_td(prev, status_td);

    status_td->next_td.terminate = 1;
    status_td->packet_header     = UHCI_TD_HEADER(data_in ? UHCI_TD_PID_OUT : UHCI_TD_PID_IN, device_address, 0, 1, 0);
    status_td->status            = UHCI_TD_ACTIVE | UHCI_TD_IOC | (3u << 27) | (low_speed ? UHCI_TD_LS : 0);
    status_td->buffer_pointer    = 0U;

    /* Add into QH schedule */
    res = uhci_insert_qh_and_wait_td(controller, qh, setup_td, timeout_ms);

cleanup:
    uhci_remove_qh(controller, qh);
    uhci_free_td_chain(setup_td);
    uhci_free_qh(qh);

    return res;
}

/* Only call this through usb_bulk_transfer()! This relies on the NULL checks from that function. */
static int uhci_bulk_transfer(usb_endpoint_t *endpoint, uint8_t *buffer, size_t length, uint32_t timeout_ms) {
    int res = 0;

    /* Split the buffer into chunks */
    uint16_t max_packet_size = endpoint->max_packet_size;

    if (max_packet_size == 0) {
        printf("ERROR: KERNEL FAULT: uhci_bulk_transfer: max_packet_size is 0!\n");
        return -EINVAL;
    }

    bool data_in  = (endpoint->address & 0x80) ? true : false;
    uint8_t ep_no = endpoint->address & 0x7F;
    usb_device_t *dev
        = endpoint->interface->device; /* This is NULL-checked in usb_bulk_transfer() before this function is called */
    uint8_t dev_addr = dev->address;

    uhci_host_driver_data_t *host_driver_data = (uhci_host_driver_data_t *)dev->host_driver_data;
    if (!host_driver_data) {
        printf("ERROR: uhci_bulk_transfer: host driver data is NULL!\n");
        return -EIO;
    }

    if (timeout_ms == 0)
        timeout_ms = ((length + max_packet_size - 1) / max_packet_size) * UHCI_DEFAULT_BULK_TIMEOUT_PER_PACKET;

    /* Setup packet */
    struct uhci_qh *qh = uhci_alloc_qh();
    if (!qh) {
        printf("ERROR: uhci_bulk_transfer: failed to allocate QH for bulk transfer.\n");
        return -1;
    }

    qh->horiz_link_ptr.enable   = 1;
    qh->element_link_ptr.enable = 1; /* This will be re-enabled once the first TD is linked */

    struct uhci_td *prev = NULL;

    size_t offs = 0;
    int toggle  = 1;
    while (offs < length) {
        uint16_t packet_len = min(max_packet_size, length - offs);

        struct uhci_td *td_next = uhci_alloc_td();
        if (!td_next) {
            printf("ERROR: uhci_bulk_transfer: couldn't allocate transfer descriptor.\n");
            res = -ENOMEM;
            goto cleanup;
        }

        if (prev) {
            link_td(prev, td_next);
        } else {
            qh->data_first_td           = (uint64_t)td_next;
            qh->element_link_ptr.enable = 0;
            qh->element_link_ptr.type   = UHCI_FRAME_LIST_ENTRY_TYPE_TD;
            qh->element_link_ptr.ptr    = (get_physaddr32((uint64_t)td_next, kernel_mm)) >> 4;
        }

        td_next->next_td.terminate = 1;
        td_next->packet_header
            = UHCI_TD_HEADER(data_in ? UHCI_TD_PID_IN : UHCI_TD_PID_OUT, dev_addr, ep_no, toggle, packet_len);
        td_next->status = UHCI_TD_ACTIVE | UHCI_TD_SPD | (3u << 27) | (dev->low_speed ? UHCI_TD_LS : 0);

        td_next->buffer_pointer = get_physaddr32((uint64_t)buffer + offs, kernel_mm);
        if (td_next->buffer_pointer == 0) {
            printf("ERROR: uhci_bulk_transfer: buffer pointer is NULL or above-4G.\n");
            res = -EINVAL;
            goto cleanup;
        }

        prev = td_next;

        offs   += packet_len;
        toggle ^= 1;
    }

    /* Interrupt on completion of the last td */
    prev->status |= UHCI_TD_IOC;

    /* Add into QH schedule */
    res = uhci_insert_qh_and_wait_td(dev->host_driver_data, qh, (struct uhci_td *)qh->data_first_td, timeout_ms);

    if (res == -1) {
        /* Timeout */
        printf("ERROR: uhci_bulk_transfer: timeout reached\n");
        printf("cmdreg: %.4x, stsreg: %.4x\n", uhci_read_register(dev->host_driver_data, UHCI_IO_USBCMD),
               uhci_read_register(dev->host_driver_data, UHCI_IO_USBSTS));
    } else if (res == -2) {
        printf("ERROR: uhci_bulk_transfer: TD error mask set\n");
        res = -1;
    }

cleanup:
    uhci_remove_qh(dev->host_driver_data, qh);
    if (qh->data_first_td) uhci_free_td_chain((struct uhci_td *)qh->data_first_td);
    uhci_free_qh(qh);

    return res;
}

static void uhci_interrupt_callback(struct uhci_pending *p) {
    struct uhci_irq_data *data = (struct uhci_irq_data *)p->arg;

    data->real_callback(data->data, data->buf, data->len, p->result);
}

static usb_irq_transfer_t *uhci_interrupt_start(usb_endpoint_t *endpoint, size_t len, usb_irq_done_t done, void *data) {
    struct uhci_qh *qh = uhci_alloc_qh();
    if (!qh) {
        printf("uhci: ERROR: failed to allocate QH for interrupt transfer.\n");
        return NULL;
    }

    struct uhci_td *td = uhci_alloc_td();
    if (!td) {
        printf("uhci: ERROR: failed to allocate TD for interrupt transfer.\n");
        uhci_free_qh(qh);
        return NULL;
    }

    void *buf = kmalloc_heap(len);
    if (!buf) {
        printf("uhci: ERROR: failed to allocate buf for interrupt transfer.\n");
        uhci_free_qh(qh);
        uhci_free_td(td);
        return NULL;
    }

    usb_device_t *dev = endpoint->interface->device;
    uint8_t dev_addr  = dev->address;

    qh->data_first_td = (uint64_t)td;

    td->next_td.terminate = 1;
    td->packet_header     = UHCI_TD_HEADER(UHCI_TD_PID_IN, dev_addr, endpoint->address & 0x7F, 0, len);
    td->status            = UHCI_TD_ACTIVE | UHCI_TD_IOC | UHCI_TD_SPD | (3u << 27) | (dev->low_speed ? UHCI_TD_LS : 0);
    td->buffer_pointer    = get_physaddr32((physptr_t)buf, kernel_mm);
    if (td->buffer_pointer == 0) {
        printf("uhci: ERROR: buf physaddr is NULL or above 4GB limit for UHCI.\n");
        uhci_free_td(td);
        uhci_free_qh(qh);
        kfree_heap(buf);
        return NULL;
    }

    qh->horiz_link_ptr.enable = 1;

    qh->element_link_ptr.enable = 0;
    qh->element_link_ptr.type   = UHCI_FRAME_LIST_ENTRY_TYPE_TD;
    qh->element_link_ptr.ptr    = (get_physaddr32((uint64_t)td, kernel_mm)) >> 4;

    struct uhci_irq_data *arg = kmalloc_heap(sizeof(struct uhci_irq_data));
    if (!arg) {
        printf("uhci: ERROR: failed to allocate arg.\n");
        uhci_free_td(td);
        uhci_free_qh(qh);
        kfree_heap(buf);
        return NULL;
    }

    *arg = (struct uhci_irq_data) {
        .buf           = buf,
        .len           = len,
        .endpoint      = endpoint,
        .real_callback = done,
        .data          = data,
    };

    /* Add into QH schedule */
    struct uhci_pending *p
        = uhci_insert_periodic_qh((uhci_host_driver_data_t *)endpoint->interface->device->host_driver_data, qh, td,
                                  uhci_interrupt_callback, arg, endpoint->interval);

    if (!p) {
        printf("uhci: ERROR: uhci_insert_periodic_qh() failed.\n");
        uhci_free_td(td);
        uhci_free_qh(qh);
        kfree_heap(buf);
        kfree_heap(arg);
        return NULL;
    }
    return (usb_irq_transfer_t *)p;
}

static void uhci_interrupt_stop(usb_irq_transfer_t *transfer) {
    struct uhci_pending *p     = (struct uhci_pending *)transfer;
    struct uhci_irq_data *data = p->arg;

    uhci_controller_t *controller = (uhci_host_driver_data_t *)data->endpoint->interface->device->host_driver_data;

    bool _i = irq_save();
    mutex_lock(&controller->qh_lock);

    struct uhci_pending **slot = &controller->pending_transfers;
    while (*slot && *slot != p) {
        slot = &(*slot)->next;
    }

    if (!*slot) {
        panic("uhci_interrupt_stop(): not found!\n");
    }

    *slot = p->next;

    mutex_unlock(&controller->qh_lock);
    irq_restore(_i);

    uhci_remove_qh((uhci_host_driver_data_t *)data->endpoint->interface->device->host_driver_data, p->qh);
    uhci_free_td_chain(p->first_td);
    uhci_free_qh(p->qh);

    data->endpoint->irq = NULL;

    kfree_heap(data->buf);
    kfree_heap(data);
    kfree_heap(p);
}

struct uhci_dev_status_poll_args {
    uhci_controller_t *controller;
    uint8_t port_num;
    uint16_t desired_status_set_mask;
    uint16_t desired_status_clear_mask;
    uint16_t timeout_ms;
    uint8_t repeat_count;

    bool free_after_completion;

    void (*callback)(void *data);
    void *callback_data;
};

static void uhci_dev_status_poll_callback(void *data) {
    struct uhci_dev_status_poll_args *args = (struct uhci_dev_status_poll_args *)data;

    uint16_t port_status = uhci_read_register(args->controller, UHCI_IO_PORTSC1 + (args->port_num * 2));

    if ((port_status & args->desired_status_set_mask) == args->desired_status_set_mask
        && (port_status & args->desired_status_clear_mask) == 0) {
        // Desired status reached

        if (args->callback) {
            args->callback(args->callback_data);
        }

        // We free this afterwords since the callback might want to access it
        if (args->free_after_completion) kfree_heap(args);
        return;
    }

    if (args->repeat_count > 0) {
        args->repeat_count--;
        set_timeout(args->timeout_ms, uhci_dev_status_poll_callback, data);
    } else {
        printf("uhci: port %d did not reach desired status of 0x%04x set and 0x%04x clear within timeout\n",
               args->port_num, args->desired_status_set_mask, args->desired_status_clear_mask);
        if (args->free_after_completion) kfree_heap(args);
    }
}

static bool uhci_host_driver_populated         = false;
static struct usb_host_driver uhci_host_driver = { 0 };

static int uhci_host_driver_control_transfer_func(usb_device_t *dev, const uint8_t *setup_packet, uint8_t *data_buffer,
                                                  size_t data_length, bool data_in, uint32_t timeout_ms) {
    return uhci_control_transfer((uhci_host_driver_data_t *)dev->host_driver_data, dev->address,
                                 data_in ? dev->ep0_in.max_packet_size : dev->ep0_out.max_packet_size, dev->low_speed,
                                 setup_packet, data_buffer, data_length, data_in, timeout_ms);
}

// Just to prevent console messages from interleaving
static mutex device_connected_mutex = MUTEX_INIT;

static void uhci_device_connected_callback_func(void *data) {
    mutex_lock(&device_connected_mutex);
    struct uhci_dev_status_poll_args *args = (struct uhci_dev_status_poll_args *)data;
    const uint16_t reg_offset              = UHCI_IO_PORTSC1 + (args->port_num * 2);

    uint16_t port_status = uhci_read_register(args->controller, reg_offset);
    if (!(port_status & UHCI_PORTSCREG_CONN_STATUS)) {
        printf("uhci: no device connected on port %d.\n", args->port_num);
        mutex_unlock(&device_connected_mutex);
        return;
    }

    printf("uhci: device connected on port %d.\n", args->port_num);

    /* Clear the CSC bit (by writing 1 to it) */
    uhci_set_register_bits(args->controller, reg_offset, UHCI_PORTSCREG_CONN_STATUS_CHANGED);
    kthread_sleep_ms(100);

    /* Verify connection status is still set */
    port_status = uhci_read_register(args->controller, UHCI_IO_PORTSC1 + (args->port_num * 2));
    if (!(port_status & UHCI_PORTSCREG_CONN_STATUS)) {
        printf("uhci: error: device no longer connected on port %d.\n", args->port_num);
        mutex_unlock(&device_connected_mutex);
        return;
    }

    /* Reset the port */
    uhci_set_register_bits(args->controller, reg_offset, UHCI_PORTSCREG_RESET);
    kthread_sleep_ms(100);
    uhci_clear_register_bits(args->controller, reg_offset, UHCI_PORTSCREG_RESET);
    kthread_sleep_ms(50);
    uhci_set_register_bits(args->controller, reg_offset, UHCI_PORTSCREG_PORT_ENABLE);
    port_status = uhci_read_register(args->controller, UHCI_IO_PORTSC1 + (args->port_num * 2));

    uint16_t cnt = 0;

    /* Wait for device enable (100ms max) */
    while (!(port_status & UHCI_PORTSCREG_PORT_ENABLE) && (cnt < 100)) {
        port_status = uhci_read_register(args->controller, UHCI_IO_PORTSC1 + (args->port_num * 2));
        kthread_sleep_ms(10);
        cnt += 10;
    }

    if (!(port_status & UHCI_PORTSCREG_PORT_ENABLE) && (cnt < 100)) {
        printf("uhci: error: device reset failed on port %d\n", args->port_num);
        mutex_unlock(&device_connected_mutex);
        return;
    }

    printf("uhci: device on port %d has status %.4x\n", args->port_num, port_status);

    /* Set address */
    int addr_res = uhci_next_dev_address(args->controller);
    if (addr_res <= 0 || addr_res > 127) {
        /* TODO: print controller details for easier debugging */
        printf("ERROR: uhci_device_connected_callback_func: no more free device addresses.\n");
        mutex_unlock(&device_connected_mutex);
        return;
    }

    if (!uhci_host_driver_populated) {
        uhci_host_driver = usb_populate_host_driver(uhci_host_driver_control_transfer_func, uhci_bulk_transfer,
                                                    uhci_interrupt_start, uhci_interrupt_stop);
        uhci_host_driver_populated = true;
    }

    uint16_t portsc = uhci_read_register(args->controller, UHCI_IO_PORTSC1 + (args->port_num * 2));
    bool low_speed  = portsc & (1 << 8);

    usb_device_t *dev = usb_setup_device(NULL, &args->controller->bus, (uint8_t)addr_res, args->port_num, low_speed,
                                         &uhci_host_driver, (uhci_host_driver_data_t *)args->controller);

    if (!dev) {
        printf("ERROR: uhci_device_connected_callback_func: usb_setup_device() failed.\n");
        uhci_free_dev_address(args->controller, addr_res);
    }
    mutex_unlock(&device_connected_mutex);
}

static int uhci_td_chain_status(struct uhci_td *td) {
    while (td) {
        if (td->status & UHCI_TD_STALLED) {
            return -EIO; // Failure
        }
        if (td->status & UHCI_TD_ACTIVE) {
            return 0; // In progress
        }
        if (!td->data_next) {
            return 1; // Complete
        }
        if ((td->status & UHCI_TD_SPD) && ((td->status + 1) & 0x7FF) < (((td->packet_header >> 21) + 1) & 0x7FF)) {
            return 1; // Short packet: the controller skips the rest of the chain
        }
        td = (struct uhci_td *)td->data_next;
    }

    return 0; // Still in progress
}

static void uhci_irq_routine(registers_t *regs, void *data) {
    uhci_controller_t *controller = (uhci_controller_t *)data;

    uint16_t status = uhci_read_register(controller, UHCI_IO_USBSTS);
    uhci_write_register(controller, UHCI_IO_USBSTS, status & 0x07); /* Clear INT, ERR, etc. */

    mutex_lock(&controller->qh_lock);

    struct uhci_pending **slot = &controller->pending_transfers;
    while (*slot) {
        struct uhci_pending *p = *slot;
        int status             = uhci_td_chain_status(p->first_td);
        if (!status) {
            slot = &p->next;
            continue;
        }

        p->result = status < 0 ? status : 0;
        if (p->callback) {
            // Periodic
            void (*callback)(struct uhci_pending *p) = p->callback;

            if (callback != UHCI_CALLBACK_DEAD) {
                if (status > 0) {
                    // Rearm
                    bool toggle = p->first_td->packet_header & (1 << 19);
                    toggle ? (p->first_td->packet_header &= ~(1 << 19)) : (p->first_td->packet_header |= (1 << 19));
                    p->first_td->status
                        = UHCI_TD_ACTIVE | UHCI_TD_IOC | UHCI_TD_SPD | (3u << 27)
                          | (((struct uhci_irq_data *)p->arg)->endpoint->interface->device->low_speed ? UHCI_TD_LS : 0);
                    p->qh->element_link_ptr.ptr    = (get_physaddr32((uint64_t)p->first_td, kernel_mm)) >> 4;
                    p->qh->element_link_ptr.enable = 0;
                    p->qh->element_link_ptr.type   = UHCI_FRAME_LIST_ENTRY_TYPE_TD;
                } else {
                    // Stalled; owner removes it
                    p->callback = UHCI_CALLBACK_DEAD;
                }
                callback(p);
            }

            slot = &p->next;
        } else {
            // One-shot
            *slot = p->next;
            complete(&p->done);
        }
    }

    mutex_unlock(&controller->qh_lock);

    apic_send_eoi();
}

int uhci_init(uhci_controller_t *controller, pci_device_t *pci_dev) {
    /* First, make sure our pci_dev is actually an UHCI controller */
    if (pci_dev->class_code != PCI_CLASS_SERIAL_BUS) {
        printf(
            "ERROR: uhci_init was passed a pci device that isn't a serial bus controller (expected class %.2x, actual "
            "%.2x)!\n",
            PCI_CLASS_SERIAL_BUS, pci_dev->class_code);
        return -1;
    }

    if (pci_dev->subclass_code != PCI_SUBCLASS_SERIAL_BUS_CONTROLLER_USB) {
        printf("ERROR: uhci_init was passed a serial bus controller that isn't a USB controller (expected subclass "
               "%.2x, actual %.2x)!\n",
               PCI_SUBCLASS_SERIAL_BUS_CONTROLLER_USB, pci_dev->subclass_code);
        return -1;
    }

    if (pci_dev->prog_if != PCI_PROGIF_SERIAL_BUS_CONTROLLER_USB_CONTROLLER_UHCI) {
        printf("ERROR: uhci_init was passed a usb controller that isn't an UHCI host controller (expected progif %.2x, "
               "actual %.2x)!\n",
               PCI_PROGIF_SERIAL_BUS_CONTROLLER_USB_CONTROLLER_UHCI, pci_dev->prog_if);
        return -1;
    }

    /* Next, start populating the controller struct */
    memset(controller, 0, sizeof(uhci_controller_t));
    controller->pci_dev = pci_dev;

    /* The I/O base address can technically be at any BAR; we must find one with bit 0 set */
    for (int bar_idx = 0; bar_idx < 6; bar_idx++) {
        uint32_t bar_value = 0;
        switch (bar_idx) {
        case 0:
            bar_value = pci_dev->bar0;
            break;
        case 1:
            bar_value = pci_dev->bar1;
            break;
        case 2:
            bar_value = pci_dev->bar2;
            break;
        case 3:
            bar_value = pci_dev->bar3;
            break;
        case 4:
            bar_value = pci_dev->bar4;
            break;
        case 5:
            bar_value = pci_dev->bar5;
            break;
        }

        if (bar_value & 0x1) {
            controller->io_base = bar_value & ~0x3; /* Mask off the bottom 2 bits */
            break;
        }
    }

    /**
     * Steps to initialize UHCI controller:
     *  1. Disable BIOS USB legacy support (if applicable)
     *  2. Set I/O bus mastering in PCI
     *  3. Reset the controller
     *  4. Setup frame list
     *  5. Enable interrupts
     *  6. Find out number of ports
     *  7. Start the controller
     */

    /**
     * Step 1: Disable BIOS USB legacy support by writing 0x2000 to the PCI register 0xC0
     */
    pci_write(pci_dev->bus, pci_dev->device, pci_dev->function, 0xC0, 0x2000);

    /**
     * Step 2: Set I/O bus mastering in PCI command register, as well as enable I/O space
     */
    pci_set_command_bits(pci_dev->bus, pci_dev->device, pci_dev->function, PCI_CMD_IO_SPACE | PCI_CMD_BUS_MASTER);

    /**
     * Step 3: Reset the controller by stopping it, setting UHCI_CMDREG_GLOBAL_RESET (will need to be manually cleared
     * after 10ms), and setting UHCI_CMDREG_HC_RESET and waiting for it to clear.
     */
    uhci_clear_register_bits(controller, UHCI_IO_USBCMD, UHCI_CMDREG_RUN);

    uhci_set_register_bits(controller, UHCI_IO_USBCMD, UHCI_CMDREG_GLOBAL_RESET);
    kthread_sleep_ms(10);
    uhci_clear_register_bits(controller, UHCI_IO_USBCMD, UHCI_CMDREG_GLOBAL_RESET);

    uhci_set_register_bits(controller, UHCI_IO_USBCMD, UHCI_CMDREG_HC_RESET);

    while (uhci_read_register(controller, UHCI_IO_USBCMD) & UHCI_CMDREG_HC_RESET) {
        // Wait for HC_RESET to clear
    }

    /**
     * Step 4: Setup frame list:
     *  a. Allocate 4k-aligned physical memory for frame list (1024 entries of 4 bytes each)
     *  b. Initialize all entries to disabled (bit 0 = 1)
     *  c. Write physical address of frame list to FRBASEADD register
     */
    controller->frame_list_phys = find_next_free_frame();

    if (controller->frame_list_phys == 0 || controller->frame_list_phys >= UINT32_MAX) {
        printf("ERROR: uhci_init failed to allocate frame list memory!\n");
        return -1;
    }

    controller->frame_list_base = (struct uhci_frame_list_entry *)phys_to_virt(controller->frame_list_phys);
    memset(controller->frame_list_base, 0, 4096);

    /* 32 -> 16 -> 8 -> 4 -> 2 -> 1 ms queue heads */
    controller->qh_1ms.horiz_link_ptr.ptr  = 0;
    controller->qh_2ms.horiz_link_ptr.ptr  = get_physaddr32((uint64_t)&controller->qh_1ms, kernel_mm) >> 4;
    controller->qh_4ms.horiz_link_ptr.ptr  = get_physaddr32((uint64_t)&controller->qh_2ms, kernel_mm) >> 4;
    controller->qh_8ms.horiz_link_ptr.ptr  = get_physaddr32((uint64_t)&controller->qh_4ms, kernel_mm) >> 4;
    controller->qh_16ms.horiz_link_ptr.ptr = get_physaddr32((uint64_t)&controller->qh_8ms, kernel_mm) >> 4;
    controller->qh_32ms.horiz_link_ptr.ptr = get_physaddr32((uint64_t)&controller->qh_16ms, kernel_mm) >> 4;

    controller->qh_1ms.horiz_link_ptr.type  = UHCI_FRAME_LIST_ENTRY_TYPE_QH;
    controller->qh_2ms.horiz_link_ptr.type  = UHCI_FRAME_LIST_ENTRY_TYPE_QH;
    controller->qh_4ms.horiz_link_ptr.type  = UHCI_FRAME_LIST_ENTRY_TYPE_QH;
    controller->qh_8ms.horiz_link_ptr.type  = UHCI_FRAME_LIST_ENTRY_TYPE_QH;
    controller->qh_16ms.horiz_link_ptr.type = UHCI_FRAME_LIST_ENTRY_TYPE_QH;
    controller->qh_32ms.horiz_link_ptr.type = UHCI_FRAME_LIST_ENTRY_TYPE_QH;

    /* 1ms is end of link */
    controller->qh_1ms.horiz_link_ptr.enable = 1;

    /* Disable vertical pointers */
    controller->qh_1ms.element_link_ptr.enable  = 1;
    controller->qh_2ms.element_link_ptr.enable  = 1;
    controller->qh_4ms.element_link_ptr.enable  = 1;
    controller->qh_8ms.element_link_ptr.enable  = 1;
    controller->qh_16ms.element_link_ptr.enable = 1;
    controller->qh_32ms.element_link_ptr.enable = 1;

    for (int i = 0; i < 1024; i++) {
        if ((i % 32) == 0) {
            controller->frame_list_base[i].enable = 0;
            controller->frame_list_base[i].type   = UHCI_FRAME_LIST_ENTRY_TYPE_QH;
            controller->frame_list_base[i].ptr    = get_physaddr32((uint64_t)&controller->qh_32ms, kernel_mm) >> 4;
        } else if ((i % 16 == 0)) {
            controller->frame_list_base[i].enable = 0;
            controller->frame_list_base[i].type   = UHCI_FRAME_LIST_ENTRY_TYPE_QH;
            controller->frame_list_base[i].ptr    = get_physaddr32((uint64_t)&controller->qh_16ms, kernel_mm) >> 4;
        } else if ((i % 8 == 0)) {
            controller->frame_list_base[i].enable = 0;
            controller->frame_list_base[i].type   = UHCI_FRAME_LIST_ENTRY_TYPE_QH;
            controller->frame_list_base[i].ptr    = get_physaddr32((uint64_t)&controller->qh_8ms, kernel_mm) >> 4;
        } else if ((i % 4 == 0)) {
            controller->frame_list_base[i].enable = 0;
            controller->frame_list_base[i].type   = UHCI_FRAME_LIST_ENTRY_TYPE_QH;
            controller->frame_list_base[i].ptr    = get_physaddr32((uint64_t)&controller->qh_4ms, kernel_mm) >> 4;
        } else if ((i % 2 == 0)) {
            controller->frame_list_base[i].enable = 0;
            controller->frame_list_base[i].type   = UHCI_FRAME_LIST_ENTRY_TYPE_QH;
            controller->frame_list_base[i].ptr    = get_physaddr32((uint64_t)&controller->qh_2ms, kernel_mm) >> 4;
        } else {
            controller->frame_list_base[i].enable = 0;
            controller->frame_list_base[i].type   = UHCI_FRAME_LIST_ENTRY_TYPE_QH;
            controller->frame_list_base[i].ptr    = get_physaddr32((uint64_t)&controller->qh_1ms, kernel_mm) >> 4;
        }
    }

    uhci_write_register(controller, UHCI_IO_FRBASEADD, (uint16_t)(controller->frame_list_phys & 0xFFFF));
    uhci_write_register(controller, UHCI_IO_FRBASEADD + 2, (uint16_t)((controller->frame_list_phys >> 16) & 0xFFFF));

    /**
     * Step 5: Enable interrupts by setting bits in USBINTR register
     */
    uhci_set_register_bits(controller, UHCI_IO_USBINTR,
                           UHCI_INTRREG_TIMEOUTCRC | UHCI_INTRREG_RESUME | UHCI_INTRREG_COMPLETE
                               | UHCI_INTRREG_SHORTPACKET);

    /**
     * Step 6: Find out number of ports. This isn't stored anywhere, so we have to check all port registers. If bit
     * 7 is set and the value is not 0xFFFF, then we have a valid port.
     */
    int num_ports = 0;
    for (int port_idx = 0; port_idx < 8; port_idx++) {
        uint16_t portsc = uhci_read_register(controller, UHCI_IO_PORTSC1 + (port_idx * 2));
        if ((portsc & 0x80) && (portsc != 0xFFFF)) {
            num_ports++;
        } else {
            printf("uhci: end port register = %d\n", portsc);
            break;
        }
    }

    printf("uhci: detected %d ports on UHCI controller at PCI %02x:%02x.%x (BAR 0x%p)\n", num_ports, pci_dev->bus,
           pci_dev->device, pci_dev->function, controller->io_base);

    /**
     * Step 7: Start the controller by setting UHCI_CMDREG_RUN and UHCI_CMDREG_MAX_PACKET_SIZE (to enable 64-byte
     * transfers) in USBCMD register
     */
    uhci_set_register_bits(controller, UHCI_IO_USBCMD, UHCI_CMDREG_RUN | UHCI_CMDREG_MAX_PACKET_SIZE);

    /* Setup controller bus */
    /* TODO: do this */
    controller->bus.id   = 0;
    controller->bus.data = controller;

    /* Register IRQ */
    uint32_t irq_no = pci_read(pci_dev->bus, pci_dev->device, pci_dev->function, PCI_REG_INTERRUPT_NO) & 0xFF;

    printf("uhci: registering irq %u\n", irq_no);
    irq_install(irq_no, true, uhci_irq_routine, controller);

    for (int port = 0; port < num_ports; port++) {
        struct uhci_dev_status_poll_args *data = kmalloc_heap(sizeof(struct uhci_dev_status_poll_args));
        if (!data) {
            printf("OOM: uhci_init failed to allocate memory for device status poll args!\n");
            continue;
        }

        *data = (struct uhci_dev_status_poll_args) {
            .controller                = controller,
            .port_num                  = port,
            .desired_status_set_mask   = UHCI_PORTSCREG_CONN_STATUS_CHANGED,
            .desired_status_clear_mask = 0,
            .timeout_ms                = 100,
            .repeat_count              = 50,
            .free_after_completion     = true,
            .callback                  = uhci_device_connected_callback_func,
            .callback_data             = data,
        };

        set_timeout(100, uhci_dev_status_poll_callback, data);
    }
    return 0;
}

#endif // __KERNEL_SUPPORT_DEV_USB_UHCI