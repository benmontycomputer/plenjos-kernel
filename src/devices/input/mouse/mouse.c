#include "mouse.h"

#include "devices/manager.h"
#include "devices/sysdrivers.h"
#include "kernel.h"
#include "lib/special_mem/fixed_size_allocator.h"
#include "lib/stdio.h"
#include "lib/string.h"

#include <stdint.h>
static fixed_size_allocator_t _mouse_fsa = FSA_DEFAULT(sizeof(mouse_buffer_state_t));

#define MAX_MICE 16

mutex mice_lock                           = MUTEX_INIT;
mouse_buffer_state_t *mice[MAX_MICE] = { NULL };

static ssize_t mouse_read(vfs_handle_t *handle, void *buf, size_t len);

endpoint_driver_t _mouse_endpoint_driver = {
    .flags = 0,
    .major = ENDPOINT_MOUSE,
    .read  = mouse_read,
    .write = NULL,
    .seek  = NULL,
};

static void advance_tail(mouse_buffer_state_t *mouse_buffer_state) {
    mouse_buffer_state->tail = (mouse_buffer_state->tail + 1) % MOUSE_BUFFER_SIZE;
}

static void advance_head(mouse_buffer_state_t *mouse_buffer_state) {
    mouse_buffer_state->head = (mouse_buffer_state->head + 1) % MOUSE_BUFFER_SIZE;
}

bool mouse_buffer_empty(mouse_buffer_state_t *mouse_buffer_state) {
    return (!mouse_buffer_state->full) && (mouse_buffer_state->head == mouse_buffer_state->tail);
}

bool mouse_buffer_full(mouse_buffer_state_t *mouse_buffer_state) {
    return mouse_buffer_state->full;
}

void mouse_buffer_push(mouse_buffer_state_t *mouse_buffer_state, mouse_event_t event) {
    mouse_buffer_state->buffer[mouse_buffer_state->head] = event;

    if (mouse_buffer_state->full) {
        advance_tail(mouse_buffer_state);
    }
    advance_head(mouse_buffer_state);

    mouse_buffer_state->full = (mouse_buffer_state->head == mouse_buffer_state->tail);
}

int mouse_buffer_pop(mouse_buffer_state_t *mouse_buffer_state, mouse_event_t *data) {
    if (mouse_buffer_empty(mouse_buffer_state)) return -1;

    *data = mouse_buffer_state->buffer[mouse_buffer_state->tail];

    advance_tail(mouse_buffer_state);

    mouse_buffer_state->full = false;

    return 0;
}

static ssize_t mouse_read(vfs_handle_t *handle, void *buf, size_t len) {
    if (len % sizeof(mouse_event_t)) {
        kout(KERNEL_WARN, "mouse_read(): len must be a perfect multiple of sizeof(mouse_event_t)!");
        return -EINVAL;
    }

    endpoint_t *endpoint            = devfs_get_endpoint_from_handle(handle);
    mouse_buffer_state_t *buf_state = (mouse_buffer_state_t *)endpoint->func_args;
    size_t res                      = 0;
    while (res < len) {
        int pop_res = mouse_buffer_pop(buf_state, (mouse_event_t *)((uint8_t *)buf + res));
        if (pop_res) {
            break;
        }
        res += sizeof(mouse_event_t);
    }
    return res;
}


int mouse_register(mouse_buffer_state_t **out, endpoint_t **endpoint_out) {
#ifdef _KERNEL_EXTRA_CHECKS_FOR_NULL_ARGS
    if (!out) {
        kout(KERNEL_PANIC, "mouse_register(): out must not be NULL!\n");
        return -EINVAL;
    }
#endif
    mutex_lock(&mice_lock);
    for (int i = 0; i < MAX_MICE; i++) {
        if (!mice[i]) {
            mice[i] = (mouse_buffer_state_t *)fsa_alloc(&_mouse_fsa);
            *out         = mice[i];

            char name[NAME_MAX + 1];
            populate_string_hexnum(name, sizeof(name), "mouse", (uint32_t)i);

            // TODO: hw dev
            endpoint_t *endpoint
                = register_device_endpoint(name, &_mouse_endpoint_driver, (uint64_t)i, NULL, mice[i]);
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