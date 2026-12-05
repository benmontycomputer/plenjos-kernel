// https://wiki.osdev.org/Programmable_Interval_Timer

#include "pit.h"

#include "arch/x86_64/apic/apic.h"
#include "arch/x86_64/apic/ioapic.h"
#include "arch/x86_64/common.h"
#include "arch/x86_64/irq.h"
#include "devices/io/ports.h"
#include "lib/stdio.h"
#include "memory/kmalloc.h"
#include "timer.h"

volatile uint64_t pit_count;

static void pit_timer_callback(void *data) {
    struct ktimer *t = data;
    t->callback(t->data);
    kfree_heap(t);
}

static void pit_irq(registers_t *regs, void *data) {
    if (pit_count >= UINT64_MAX) pit_count = 0;

    pit_count++;

    // TODO: separate timers into PIT and HPET ones (or HPET only?)

    // IRQ handler, so no need to check/disable interrupts
    for (;;) {
        mutex_lock(&ktimer_head_lock);
        struct ktimer *t = ktimer_head;
        if (!t || t->deadline > pit_count) {
            mutex_unlock(&ktimer_head_lock);
            break;
        }
        ktimer_head = t->next;
        mutex_unlock(&ktimer_head_lock);

        if (t->callback) {
            delegate_kernel_task(pit_timer_callback, t);
        } else {
            complete(&t->done);
        }
    }

    apic_send_eoi();
}

static void pit_timer_install() {
    irq_register_routine(0, pit_irq, NULL);
    irq_register_routine(2, pit_irq, NULL);
}

static void pit_timer_remove() {
    irq_unregister_routine(0);
    irq_unregister_routine(2);
}

static void set_pit_count(unsigned count) {
    // Set low byte
    outb(0x40, count & 0xFF);          // Low byte
    outb(0x40, (count & 0xFF00) >> 8); // High byte

    return;
}

void pit_init() {
    asm volatile("cli");

    pit_timer_install();

    outb(0x43, 0b00110100); // rate generator mode
    set_pit_count(PIT_FREQ / PIT_INTERR_FREQ);

    asm volatile("sti");

    apic_send_eoi();
}

void pit_sleep(uint64_t mills) {
    uint64_t end;

    end = pit_count + (PIT_INTERR_FREQ * mills + 999) / 1000 + 1; // Add 1 in case first tick is immediate

    while (pit_count < end) {
        asm volatile("hlt");
    }
}

void pit_sleep_nohlt(uint64_t mills) {
    uint64_t end;

    end = pit_count + (PIT_INTERR_FREQ * mills + 999) / 1000 + 1; // Add 1 in case first tick is immediate

    while (pit_count < end) {
        asm volatile("pause"); // Use pause instead of hlt because this core doesn't receive interrupts
        // TODO: should we have some mechanism for the interrupt core to send IPI to wake this one instead?
    }
}

// At most 54 ms because of pit count limit
void pit_oneshot_wait_ms(uint32_t ms) {
    if (ms > 54) panic("pit_oneshot_wait_ms(): ms %u is greater than 54!\n", ms);

    uint32_t count = (PIT_FREQ * ms) / 1000;

    outb(0x61, (inb(0x61) & ~0x02) | 0x01); // channel 2 gate on, speaker off
    outb(0x43, 0b10110000);                 // channel 2, low then high byte, mode 0
    outb(0x42, count & 0xFF);
    outb(0x42, count >> 8);

    while (!(inb(0x61) & 0x20)) { // set when the count runs out
        asm volatile("pause");
    }
}