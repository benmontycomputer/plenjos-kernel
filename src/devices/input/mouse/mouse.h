#pragma once

#include "devices/manager.h"
#include "plenjos/dev/mouse.h"

typedef struct {
    int head;
    int tail;
    mouse_event_t buffer[MOUSE_BUFFER_SIZE];
    bool full;
} __attribute__((packed)) mouse_buffer_state_t;

bool mouse_buffer_empty(mouse_buffer_state_t *mouse_buffer_state);
bool mouse_buffer_full(mouse_buffer_state_t *mouse_buffer_state);

void mouse_buffer_push(mouse_buffer_state_t *mouse_buffer_state, mouse_event_t event);
int mouse_buffer_pop(mouse_buffer_state_t *mouse_buffer_state, mouse_event_t *data);

int mouse_register(mouse_buffer_state_t **out, endpoint_t **endpoint_out);