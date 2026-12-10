#pragma once

#include "lock.h"

#include <stdbool.h>

typedef struct {
    int head;
    int tail;
    bool full;
    mutex lock;
    int item_size;
    int item_count;
    char buffer[];
} ring_buffer_t;

void ring_buffer_push(ring_buffer_t *rb, void *data);
int ring_buffer_pop(ring_buffer_t *rb, void *data);