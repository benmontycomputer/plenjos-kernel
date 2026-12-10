#pragma once

#include "devices/manager.h"
#include "lib/ring_buffer.h"
#include "plenjos/dev/kbd.h"

// The size needed to allocate a ring buffer, NOT the number of items
#define KBD_RING_BUFFER_SIZE (sizeof(ring_buffer_t) + (KBD_BUFFER_SIZE * sizeof(kbd_event_t)))

int kbd_register(ring_buffer_t **out, endpoint_t **endpoint_out);