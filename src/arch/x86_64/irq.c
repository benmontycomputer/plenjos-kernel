#include "arch/x86_64/irq.h"

#include "arch/x86_64/acpi/acpi.h"
#include "arch/x86_64/apic/apic.h"
#include "arch/x86_64/apic/ioapic.h"
#include "cpu/cpu.h"
#include "kernel.h"
#include "lib/stdio.h"
#include "memory/mm.h"

#include <stdint.h>

#define TOTAL_IRQ 97

static void (*routines[TOTAL_IRQ])(registers_t *, void *) = { 0 };
static void *routines_data[TOTAL_IRQ]                     = { 0 };

void irq_handler(registers_t *regs) {
    uint64_t index = regs->int_no - 32;

    void (*handler)(registers_t *r, void *data) = routines[index];

    if (handler) handler(regs, routines_data[index]);
    else apic_send_eoi();
}

#define IOAPIC_ACTIVE_LOW (1u << 13)
#define IOAPIC_LEVEL      (1u << 15)

struct irq_route {
    uint32_t gsi;
    uint32_t flags;
};

static struct irq_route acpi_irq_route(uint8_t irq, bool is_pci) {
    struct irq_route route = { .gsi = irq, .flags = is_pci ? IOAPIC_ACTIVE_LOW | IOAPIC_LEVEL : 0 };

    uint8_t *p   = (uint8_t *)madt_header_global + sizeof(*madt_header_global);
    uint8_t *end = (uint8_t *)madt_header_global + madt_header_global->common.Length;

    while (p + sizeof(acpi_madt_record_t) <= end) {
        acpi_madt_record_t *record = (acpi_madt_record_t *)p;
        if (record->length < 2) break; // corrupt table

        if (record->type == 2) {
            acpi_madt_record_iso_t *iso = (acpi_madt_record_iso_t *)p;
            if (iso->irq_source == irq) {
                route.gsi = iso->gsi;

                unsigned polarity = iso->flags & 3;
                unsigned trigger  = (iso->flags >> 2) & 3;
                if (polarity == 1) route.flags &= ~IOAPIC_ACTIVE_LOW;
                if (polarity == 3) route.flags |= IOAPIC_ACTIVE_LOW;
                if (trigger == 1) route.flags &= ~IOAPIC_LEVEL;
                if (trigger == 3) route.flags |= IOAPIC_LEVEL;
                break;
            }
        }

        p += record->length;
    }

    return route;
}

// IPIs and APIC timer don't arrive at IOAPIC pins, so they shouldn't (and also don't need to) be unmasked
void irq_set_handler(uint8_t irq, void (*handler)(registers_t *, void *), void *data) {
    if (irq >= TOTAL_IRQ) panic("irq_set_handler(): index %d out of bounds!\n", irq);
    routines_data[irq] = data;
    routines[irq]      = handler;
}

void irq_install(uint8_t irq, bool is_pci, void (*handler)(registers_t *, void *), void *data) {
    if (irq >= (int)(sizeof(routines) / sizeof(routines[0]))) {
        panic("irq_install(): index %d out of bounds!\n", irq);
    }
    struct irq_route r = acpi_irq_route(irq, is_pci);
    // Populate handler before it can fire
    routines[irq]      = handler;
    routines_data[irq] = data;
    ioapic_route_gsi(r.gsi, mp_response->bsp_lapic_id, 32 + irq, r.flags);
}

void irq_uninstall(uint8_t irq, bool is_pci) {
    if (irq >= (int)(sizeof(routines) / sizeof(routines[0]))) {
        panic("irq_uninstall(): index %d out of bounds!\n", irq);
    }
    struct irq_route r = acpi_irq_route(irq, is_pci);
    ioapic_route_gsi(r.gsi, mp_response->bsp_lapic_id, 32 + irq, r.flags | IOAPIC_MASKED);
    // Remove handler after it is masked
    routines[irq]      = NULL;
    routines_data[irq] = NULL;
}