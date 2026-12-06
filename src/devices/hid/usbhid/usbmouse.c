#include "usbhid.h"

#ifdef __KERNEL_SUPPORT_DEV_USB_DEVICE_HID

# include "devices/input/mouse/mouse.h"
# include "kernel.h"
# include "lib/stdio.h"
# include "timer/timer.h"

static void usbmouse_report(void *data, const uint8_t *buf, size_t len, int result);

static void usbmouse_restart(void *data) {
    usb_interface_t *iface = data;
    struct usbhid_interface_driver_data *iface_driver_data
        = (struct usbhid_interface_driver_data *)iface->iface_driver_data;

    usb_interrupt_stop(&iface->endpoints[iface_driver_data->int_endpoint_no]);
    usb_interrupt_start(&iface->endpoints[iface_driver_data->int_endpoint_no], 3, usbmouse_report, iface);
}

static void usbmouse_report(void *data, const uint8_t *buf, size_t len, int result) {
    usb_interface_t *iface = (usb_interface_t *)data;
    struct usbhid_interface_driver_data *iface_driver_data
        = (struct usbhid_interface_driver_data *)iface->iface_driver_data;

    if (result) {
        // TODO: fixed # of retries before giving up?
        set_timeout(100, usbmouse_restart, iface);
        return;
    }

    (void)iface_driver_data;

    mouse_buffer_state_t *buffer_state = iface_driver_data->endpoint->func_args;
    // printf("mouse %.2x %d %d\n", buf[0], buf[1], buf[2]);

    mouse_buffer_push(
        buffer_state,
        (mouse_event_t) { .buttons = buf[0], .dx = (int)(signed char)buf[1], .dy = (int)(signed char)buf[2] });
}

int usbmouse_driver_init(usb_interface_t *iface) {
# ifdef _KERNEL_EXTRA_CHECKS_FOR_NULL_ARGS
    if (!iface) {
        kout(KERNEL_PANIC, "usbmouse_driver_init(): iface is NULL!\n");
    }
# endif

    int res = usbhid_set_protocol(iface, false);
    if (res != 0) {
        kout(KERNEL_SEVERE_EXTERNAL_FAULT, "usbmouse_driver_init(): failed to switch to boot protocol!\n");
        return -EIO;
    }

    res = usbhid_set_idle(iface, 0);
    if (res != 0) {
        // Failure is not fatal here
        kout(KERNEL_WARN, "usbmouse_driver_init(): warn: failed to set idle to 0!\n");
        res = 0;
    }

    struct usbhid_interface_driver_data *iface_driver_data
        = (struct usbhid_interface_driver_data *)iface->iface_driver_data;

    mouse_buffer_state_t *buffer_state = NULL;
    res                                = mouse_register(&buffer_state, &iface_driver_data->endpoint);

    if (res < 0) {
        kout(KERNEL_SEVERE_EXTERNAL_FAULT, "usbmouse_driver_init(): mouse_register() failed (errno %d)\n", res);
        return res;
    }

    usb_interrupt_start(&iface->endpoints[iface_driver_data->int_endpoint_no], 3, usbmouse_report, iface);
    return 0;
}

#endif // __KERNEL_SUPPORT_DEV_USB_DEVICE_HID