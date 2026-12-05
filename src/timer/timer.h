#pragma once

#include "lib/lock.h"
#include "lib/sync.h"
#include "proc/scheduler.h"

#include <stdatomic.h>
#include <stdint.h>

#define TIMER_MAX_TIMEOUTS 1024

typedef void (*timer_callback_func_t)(void *data);

struct ktimer {
    uint64_t deadline;   // PIT ticks
    struct ktimer *next; // list is sorted by deadline
    completion_t done;
    timer_callback_func_t callback;
    void *data;
};

extern mutex ktimer_head_lock;
extern struct ktimer *ktimer_head;

// Max milliseconds is UINT64_MAX - 1
int set_timeout(uint64_t milliseconds, timer_callback_func_t callback, void *data);

uint64_t kthread_sleep_ms(uint64_t ms);