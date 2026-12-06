#include "usbhid.h"

#ifdef __KERNEL_SUPPORT_DEV_USB_DEVICE_HID

# include "kernel.h"
# include "lib/stdio.h"
# include "memory/kmalloc.h"

static bool usbhid_iface_driver_initialized            = 0;
static struct usb_interface_driver usbhid_iface_driver = { 0 };

static const uint8_t usbhid_set_protocol_boot[8] = { 0x21, 0x0B, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };

static const uint8_t usbhid_set_protocol_report[8] = { 0x21, 0x0B, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00 };

int usbhid_set_protocol(usb_interface_t *iface, bool use_report) {
# ifdef _KERNEL_EXTRA_CHECKS_FOR_NULL_ARGS
    if (!iface) {
        kout(KERNEL_PANIC, "ERROR: ushbid_set_protocol: iface is NULL!\n");
        return -EINVAL;
    }
# endif

# ifdef _KERNEL_ALWAYS_CHECK_DEVICE_TYPE
    if (iface->iface_driver != &usbhid_iface_driver) {
        kout(KERNEL_PANIC, "ERROR: calling usbhid_set_protocol on a non-HID device!\n");
        return -EINVAL;
    }
# endif

    struct usbhid_interface_driver_data *driver_data = (struct usbhid_interface_driver_data *)iface->iface_driver_data;

    if (!driver_data->supports_boot) {
        if (use_report) {
            kout(KERNEL_WARN,
                 "WARN: calling usbhid_set_protocol to set the device to use the report protocol, but the device "
                 "only supports the report protocol, so we can't set protocol! Not sending anything.\n");
            return 0;
        } else {
            kout(KERNEL_SEVERE_FAULT,
                 "ERROR: usbhid_set_protocol: the boot protocol is not supported by this device!\n");
            return -EINVAL;
        }
    }

    usb_control_transfer(iface->device, use_report ? usbhid_set_protocol_report : usbhid_set_protocol_boot, NULL, 0,
                         false, 0);

    return 0;
}

int usbhid_set_idle(usb_interface_t *iface, uint8_t duration_4ms) {
    /* Requires a sub-4G physical address */
    static uint8_t pkt[8];
    pkt[0] = 0x21;
    pkt[1] = 0x0A;
    pkt[2] = 0;
    pkt[3] = duration_4ms; /* wValue: low byte = report ID, high byte = duration */
    pkt[4] = iface->i_num;
    pkt[5] = 0;
    pkt[6] = 0;
    pkt[7] = 0;
    return usb_control_transfer(iface->device, pkt, NULL, 0, false, 0);
}

int usbhid_bind_driver(usb_interface_t *iface) {
# ifdef _KERNEL_ALWAYS_CHECK_DEVICE_TYPE
    if (iface->i_class != USB_IFACE_CLASS_HID) {
        kout(KERNEL_PANIC, "ERROR: calling usbhid_bind_driver() on a non-HID interface.\n");
        return -EINVAL;
    }
# endif

    kout(KERNEL_INFO, "usbhid_bind_driver: binding driver...\n");

    if (!usbhid_iface_driver_initialized) {
        /* TODO: populate driver */
    }

    iface->iface_driver_data = kmalloc_heap(sizeof(struct usbhid_interface_driver_data));
    if (!iface->iface_driver_data) {
        kout(KERNEL_SEVERE_FAULT, "OOM ERROR: usbhid_bind_driver: failed to allocate iface->iface_driver_data.\n");
        return -ENOMEM;
    }
    iface->iface_driver = &usbhid_iface_driver;

    struct usbhid_interface_driver_data *driver_data = (struct usbhid_interface_driver_data *)iface->iface_driver_data;
    *driver_data                                     = (struct usbhid_interface_driver_data) { 0 };

    bool found = false;
    for (int e = 0; e < iface->num_endpoints; e++) {
        usb_endpoint_t *ep = &iface->endpoints[e];
        if ((ep->address & 0x80) && (ep->attributes & USB_ENDPOINT_ATTR_MASK_TYPE) == USB_ENDPOINT_ATTR_INT) {
            driver_data->int_endpoint_no = e;
            found                        = true;
        }
    }

    if (!found) {
        kout(KERNEL_SEVERE_EXTERNAL_FAULT, "usbhid_bind_driver(): couldn't find interrupt endpoint!\n");
        return -EIO;
    }

    switch (iface->i_protocol) {
    case 0x01: {
        driver_data->type = USBKBD;
        kout(KERNEL_INFO, " - device type: keyboard\n");
        break;
    }
    case 0x02: {
        driver_data->type = USBMOUSE;
        kout(KERNEL_INFO, " - device type: mouse\n");
        break;
    }
    default: {
        kout(KERNEL_INFO, " - device type unknown");
        break;
    }
    }

    driver_data->supports_boot = (iface->i_subclass == 1) ? true : false;
    if (driver_data->supports_boot) {
        kout(KERNEL_INFO, " - supports boot protocol\n");
    } else {
        kout(KERNEL_INFO, " - does not support boot protocol\n");
    }

    switch (driver_data->type) {
    case USBKBD: {
        kout(KERNEL_INFO, " - loading usbkbd driver...\n");
        usbkbd_driver_init(iface);
        break;
    }
    case USBMOUSE: {
        kout(KERNEL_INFO, " - loading usbmouse driver...\n");
        usbmouse_driver_init(iface);
        break;
    }
    default: {
        kout(KERNEL_INFO, " - NO DRIVER!\n");
    }
    }

    return 0;
}

#endif // __KERNEL_SUPPORT_DEV_USB_DEVICE_HID