#include "ring_buffer.h"

#include "arch/x86_64/common.h"
#include "kernel.h"

// Lock should be held when calling
static inline void _advance_tail(ring_buffer_t *rb) {
    rb->tail = (rb->tail + 1) % rb->item_count;
}

static inline void _advance_head(ring_buffer_t *rb) {
    rb->head = (rb->head + 1) % rb->item_count;
}

static inline bool _ring_buffer_empty(ring_buffer_t *rb) {
    return (!rb->full) && (rb->head == rb->tail);
}

static inline bool _ring_buffer_full(ring_buffer_t *rb) {
    return rb->full;
}

void ring_buffer_push(ring_buffer_t *rb, void *data) {
    bool _i = irq_save();
    mutex_lock(&rb->lock);
    memcpy(rb->buffer + (rb->item_size * rb->head), data, rb->item_size);
    if (rb->full) {
        _advance_tail(rb);
    }
    _advance_head(rb);
    rb->full = (rb->head == rb->tail);
    mutex_unlock(&rb->lock);
    irq_restore(_i);
}

int ring_buffer_pop(ring_buffer_t *rb, void *data) {
    bool _i = irq_save();
    mutex_lock(&rb->lock);
    if (_ring_buffer_empty(rb)) {
        mutex_unlock(&rb->lock);
        irq_restore(_i);
        return -1;
    }

    memcpy(data, rb->buffer + (rb->item_size * rb->tail), rb->item_size);
    _advance_tail(rb);

    rb->full = false;

    mutex_unlock(&rb->lock);
    irq_restore(_i);
    return 0;
}