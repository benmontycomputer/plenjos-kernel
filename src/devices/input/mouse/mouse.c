#include "mouse.h"

#include "devices/manager.h"
#include "devices/sysdrivers.h"
#include "kernel.h"
#include "lib/special_mem/fixed_size_allocator.h"
#include "lib/stdio.h"
#include "lib/string.h"

#include <stdint.h>
static fixed_size_allocator_t _mouse_fsa = FSA_DEFAULT(MOUSE_RING_BUFFER_SIZE);

#define MAX_MICE 16

mutex mice_lock               = MUTEX_INIT;
ring_buffer_t *mice[MAX_MICE] = { NULL };

static ssize_t mouse_read(vfs_handle_t *handle, void *buf, size_t len);

endpoint_driver_t _mouse_endpoint_driver = {
    .flags = 0,
    .major = ENDPOINT_MOUSE,
    .read  = mouse_read,
    .write = NULL,
    .seek  = NULL,
};

static ssize_t mouse_read(vfs_handle_t *handle, void *buf, size_t len) {
    if (len % sizeof(mouse_event_t)) {
        kout(KERNEL_WARN, "mouse_read(): len must be a perfect multiple of sizeof(mouse_event_t)!");
        return -EINVAL;
    }

    endpoint_t *endpoint     = devfs_get_endpoint_from_handle(handle);
    ring_buffer_t *buf_state = endpoint->func_args;
    size_t res               = 0;
    while (res < len) {
        int pop_res = ring_buffer_pop(buf_state, (uint8_t *)buf + res);
        if (pop_res) {
            break;
        }
        res += sizeof(mouse_event_t);
    }
    return res;
}

int mouse_register(ring_buffer_t **out, endpoint_t **endpoint_out) {
#ifdef _KERNEL_EXTRA_CHECKS_FOR_NULL_ARGS
    if (!out) {
        kout(KERNEL_PANIC, "mouse_register(): out must not be NULL!\n");
        return -EINVAL;
    }
#endif
    mutex_lock(&mice_lock);
    for (int i = 0; i < MAX_MICE; i++) {
        if (!mice[i]) {
            mice[i] = fsa_alloc(&_mouse_fsa);
            if (!mice[i]) {
                kout(KERNEL_WARN, "OOM: mouse_register(): fsa_alloc() failed!\n");
                return -ENOMEM;
            }
            mice[i]->item_count = MOUSE_BUFFER_SIZE;
            mice[i]->item_size  = sizeof(mouse_event_t);
            *out                = mice[i];

            char name[NAME_MAX + 1];
            populate_string_hexnum(name, sizeof(name), "mouse", (uint32_t)i);

            // TODO: hw dev
            endpoint_t *endpoint = register_device_endpoint(name, &_mouse_endpoint_driver, (uint64_t)i, NULL, mice[i]);
            if (!endpoint) {
                kout(KERNEL_SEVERE_EXTERNAL_FAULT, "mouse_register(): register_device_endpoint() failed!\n");
                fsa_free(&_mouse_fsa, mice[i]);
                mice[i] = NULL;
                mutex_unlock(&mice_lock);
                return -EIO;
            }
            mutex_unlock(&mice_lock);
            if (endpoint_out) {
                *endpoint_out = endpoint;
            }

            return i;
        }
    }

    mutex_unlock(&mice_lock);
    kout(KERNEL_SEVERE_FAULT, "mouse_register(): too many mice!\n");
    return -EIO;
}