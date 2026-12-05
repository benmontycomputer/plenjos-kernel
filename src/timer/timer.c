#include "timer.h"

#include "arch/x86_64/apic/ioapic.h"
#include "arch/x86_64/common.h"
#include "hpet.h"
#include "lib/stdio.h"
#include "lib/sync.h"
#include "memory/kmalloc.h"
#include "pit.h"

mutex ktimer_head_lock     = MUTEX_INIT;
struct ktimer *ktimer_head = NULL;

static void ktimer_add(struct ktimer *timer, uint64_t ms) {
    bool _i = irq_save();
    mutex_lock(&ktimer_head_lock);
    timer->deadline      = pit_count + (PIT_INTERR_FREQ * ms + 999) / 1000 + 1;
    struct ktimer **slot = &ktimer_head;
    while (*slot && (*slot)->deadline < timer->deadline) slot = &(*slot)->next;
    timer->next = *slot;
    *slot       = timer;
    mutex_unlock(&ktimer_head_lock);
    irq_restore(_i);
}

int set_timeout(uint64_t milliseconds, timer_callback_func_t callback, void *data) {
    // TODO: make flags for PIT, HPET support
    struct ktimer *t = kmalloc_heap(sizeof(*t)); // Can't alloc this on the stack because the function returns
    if (!t) return -ENOMEM;
    *t = (struct ktimer) { .done = COMPLETION_INIT, .callback = callback, .data = data };
    ktimer_add(t, milliseconds);
    return 0;
}

uint64_t kthread_sleep_ms(uint64_t ms) {
    if (ms == 0) return 0;
    struct ktimer t = { .done = COMPLETION_INIT };

    ktimer_add(&t, ms);
    wait_for_completion(&t.done);

    return 0;
}