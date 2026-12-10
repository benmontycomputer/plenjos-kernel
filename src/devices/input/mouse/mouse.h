#pragma once

#include "devices/manager.h"
#include "lib/ring_buffer.h"
#include "plenjos/dev/mouse.h"

// The size needed to allocate a ring buffer, NOT the number of items
#define MOUSE_RING_BUFFER_SIZE (sizeof(ring_buffer_t) + (MOUSE_BUFFER_SIZE * sizeof(mouse_event_t)))

int mouse_register(ring_buffer_t **out, endpoint_t **endpoint_out);