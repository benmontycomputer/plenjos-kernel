#pragma once

#include "lock.h"
#include "sync.h"

#include <stdbool.h>

typedef struct {
    int head;
    int tail;
    bool full;
    mutex lock;
    int item_size;
    int item_count;
    wait_queue_t pop_wq;  // Wait for not empty
    wait_queue_t push_wq; // Wait for not full
    char buffer[];
} ring_buffer_t;

#define RING_BUFFER_INIT(count, size) { .item_count = count, .item_size = size, .pop_wq = WQ_INIT, .push_wq = WQ_INIT }
#define RING_BUFFER_KMALLOC_SIZE(count, size) (sizeof(ring_buffer_t) + (size_t)(count) * (size_t)(size))

int ring_buffer_push(ring_buffer_t *rb, const void *data, bool only_if_space);
int ring_buffer_pop(ring_buffer_t *rb, void *data);

// 0 or -EINTR
int ring_buffer_push_wait(ring_buffer_t *rb, const void *data);
int ring_buffer_pop_wait(ring_buffer_t *rb, void *data);