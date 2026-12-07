#include "arch/x86_64/apic/apic.h"

#include "arch/x86_64/acpi/acpi.h"
#include "arch/x86_64/apic/ioapic.h"
#include "arch/x86_64/cpuid/cpuid.h"
#include "arch/x86_64/irq.h"
#include "cpu/cpu.h"
#include "lib/stdio.h"
#include "memory/mm.h"
#include "proc/scheduler.h"
#include "timer/pit.h"

#include <stdbool.h>
#include <stdint.h>

// osdev wiki and
// https://github.com/baponkar/KeblaOS/blob/main/kernel/src/arch/interrupt/apic/apic.c

volatile uint8_t *LAPIC_BASE = 0x0; // = 0xFEE00000;

static void write_reg(uint32_t reg, uint32_t value) {
    *((volatile uint32_t *)(LAPIC_BASE + reg)) = value;
}

void apic_send_eoi() {
    write_reg(APIC_EOI, 0);
}

static uint32_t read_reg(uint32_t reg) {
    return *((volatile uint32_t *)(LAPIC_BASE + reg));
}

bool is_apic_enabled() {
    uint64_t res = read_msr(IA32_APIC_BASE_MSR);
    return (res & IA32_APIC_BASE_MSR_ENABLE) != 0;
}

uint64_t apic_timer_tpms;

static volatile uint64_t apic_timer_ticks[MAX_CORES] = { 0 };

static void apic_timer_irq_handler(registers_t *regs, void *data) {
    uint32_t curr_core = get_curr_core();
    apic_timer_ticks[curr_core]++;

    if (cpu_cores[curr_core].online && (apic_timer_ticks[curr_core] % (1000 / SCHEDULER_TICK_HZ) == 0)) {
        ipi_wakeup_routine(regs, data);
    } else {
        apic_send_eoi();
    }
}

void apic_calibrate_timer() {
    irq_set_handler(16, apic_timer_irq_handler, NULL);

    write_reg(APIC_TIMER_DIV, 0b11);

    write_reg(APIC_TIMER_INITCNT, 0xFFFFFFFF);

    pit_oneshot_wait_ms(50);

    write_reg(APIC_LVT_TIMER, 0x10000);

    // Figure out how many APIC timer ticks have passed
    uint32_t apic_ticks    = read_reg(APIC_TIMER_CURRCNT);
    uint64_t apic_tmr_freq = (uint64_t)(0xFFFFFFFF - apic_ticks);
    apic_timer_tpms        = apic_tmr_freq / 50;
}

/* void apic_timer_sleep(uint32_t mills) {
    uint64_t end = apic_timer_ticks[get_curr_core()] + mills;

    while (apic_timer_ticks[get_curr_core()] < end) {
        asm volatile("hlt");
    }
} */

void apic_start_timer() {
    write_reg(APIC_LVT_TIMER, 48 | 0x20000);
    write_reg(APIC_TIMER_DIV, 0b11);
    write_reg(APIC_TIMER_INITCNT, apic_timer_tpms);
}

#define LAPIC_ICR_LOW  0x300
#define LAPIC_ICR_HIGH 0x310

static inline void lapic_wait_for_idle(void) {
    while (*(volatile uint32_t *)(LAPIC_BASE + 0x300) & (1 << 12)) {
        // Optionally pause to reduce bus contention
        asm volatile("pause");
    }
}

// extern void release_console();

void send_ipi(uint8_t apic_id, uint8_t vector) {
    lapic_wait_for_idle();

    // set destination
    write_reg(LAPIC_ICR_HIGH, ((uint32_t)apic_id) << 24);

    // write ICR low: vector + fixed delivery + physical dest
    write_reg(LAPIC_ICR_LOW, vector | (0 << 8)); // Delivery mode Fixed

    // Optionally wait for the IPI to be sent
    lapic_wait_for_idle();
}

void enable_apic() {
    /* Section 11.4.1 of 3rd volume of Intel SDM recommends mapping the base address page as strong uncacheable for
     * correct APIC operation. */
    // This is mapped in acpi.c

    /* Hardware enable the Local APIC if it wasn't enabled */
    if (!is_apic_enabled()) write_msr(IA32_APIC_BASE_MSR, read_msr(IA32_APIC_BASE_MSR) | IA32_APIC_BASE_MSR_ENABLE);

    write_reg(0xF0, read_reg(0xF0) | 0x100 | 0xFF);

    apic_send_eoi();
}