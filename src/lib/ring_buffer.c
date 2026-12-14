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

int ring_buffer_push(ring_buffer_t *rb, const void *data, bool only_if_space) {
    bool _i = irq_save();
    mutex_lock(&rb->lock);
    if (rb->full) {
        if (only_if_space) {
            mutex_unlock(&rb->lock);
            irq_restore(_i);
            return -ENOSPC;
        }
        _advance_tail(rb);
    }
    memcpy(rb->buffer + (rb->item_size * rb->head), data, rb->item_size);
    _advance_head(rb);
    rb->full = (rb->head == rb->tail);

    wq_signal(&rb->pop_wq, , true);

    mutex_unlock(&rb->lock);
    irq_restore(_i);

    return 0;
}

int ring_buffer_push_wait(ring_buffer_t *rb, const void *data) {
    bool _i = irq_save();
    mutex_lock(&rb->lock);
    while (_ring_buffer_full(rb)) {
        int res;
        wq_wait_event_update_killable(
            &rb->push_wq, !_ring_buffer_full(rb),
            mutex_unlock(&rb->lock) /* This one doesn't need to enable ints as wq macro does that */, /* No post */,
            res);

        if (res) {
            // The mutex has NOT been re-locked as post does not run on EINTR
            irq_restore(_i);
            return res;
        }
        mutex_lock(&rb->lock);
    }

    memcpy(rb->buffer + (rb->item_size * rb->head), data, rb->item_size);
    _advance_head(rb);
    rb->full = (rb->head == rb->tail);

    wq_signal(&rb->pop_wq, , true);

    mutex_unlock(&rb->lock);
    irq_restore(_i);

    return 0;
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

    wq_signal(&rb->push_wq, , true);

    mutex_unlock(&rb->lock);
    irq_restore(_i);
    return 0;
}

int ring_buffer_pop_wait(ring_buffer_t *rb, void *data) {
    bool _i = irq_save();
    mutex_lock(&rb->lock);
    while (_ring_buffer_empty(rb)) {
        int res;
        wq_wait_event_update_killable(
            &rb->pop_wq, !_ring_buffer_empty(rb),
            mutex_unlock(&rb->lock) /* This one doesn't need to enable ints as wq macro does that */,
            /* No post */, res);

        if (res) {
            irq_restore(_i);
            return res;
        }
        mutex_lock(&rb->lock);
    }

    memcpy(data, rb->buffer + (rb->item_size * rb->tail), rb->item_size);
    _advance_tail(rb);

    rb->full = false;

    wq_signal(&rb->push_wq, , true);

    mutex_unlock(&rb->lock);
    irq_restore(_i);
    return 0;
}