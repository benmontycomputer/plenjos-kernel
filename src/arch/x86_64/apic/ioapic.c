#include "arch/x86_64/apic/ioapic.h"

#include "arch/x86_64/acpi/acpi.h"
#include "arch/x86_64/common.h"
#include "devices/io/ports.h"
#include "lib/stdio.h"
#include "memory/mm.h"

#include <stdint.h>

// TODO: important: strong uncacheable

#define MAX_IOAPICS 8

struct ioapic {
    volatile uint32_t *regs;
    uint32_t gsi_base;
    uint32_t pins;
};

static struct ioapic ioapics[MAX_IOAPICS];
static unsigned ioapic_count;

#define IOAPICID        0x00
#define IOAPICVER       0x01
#define IOAPICARB       0x02
#define IOAPICREDTBL(n) (0x10 + 2 * (n)) // lower-32bits (add +1 for upper 32-bits)

static void ioapic_write_reg(struct ioapic *ioapic, const uint8_t reg, const uint32_t val) {
    ioapic->regs[0] = reg;
    ioapic->regs[4] = val;
}

static uint32_t ioapic_read_reg(struct ioapic *ioapic, const uint8_t reg) {
    ioapic->regs[0] = reg;
    return ioapic->regs[4];
}

static void ioapic_add(uint64_t phys, uint32_t gsi_base) {
    if (ioapic_count >= MAX_IOAPICS) {
        kout(KERNEL_WARN, "\ntoo many ioapics!\n\n");
        return;
    }

    uint64_t page = phys & ~(uint64_t)0xFFF;

    int res = vmmap(page, (void *)phys_to_virt(page), PAGE_LEN, VMA_RW, NULL, kernel_mm);
    if (res) {
        panic("enable_ioapic(): vmmap failed with res %d!\n", res);
    }

    struct ioapic *ioapic = &ioapics[ioapic_count++];
    ioapic->regs          = (uint32_t *)phys_to_virt(phys);
    ioapic->gsi_base      = gsi_base;

    ioapic->pins = ((ioapic_read_reg(ioapic, IOAPICVER) >> 16) & 0xFF) + 1;
}

static struct ioapic *ioapic_for_gsi(uint32_t gsi) {
    for (unsigned i = 0; i < ioapic_count; i++) {
        if (ioapics[i].gsi_base <= gsi && ioapics[i].gsi_base + ioapics[i].pins > gsi) {
            return &ioapics[i];
        }
    }
    return NULL;
}

void ioapic_route_gsi(uint32_t gsi, uint8_t apic_id, uint8_t vector_no, uint32_t flags) {
    struct ioapic *ioapic = ioapic_for_gsi(gsi);
    if (!ioapic) panic("ioapic_route_gsi(): no ioapic for gsi %u!\n", gsi);

    uint32_t reg_low  = IOAPICREDTBL(gsi - ioapic->gsi_base);
    uint32_t reg_high = reg_low + 1;

    // Mask temporarily so it can't fire while half-written
    ioapic_write_reg(ioapic, reg_low, ioapic_read_reg(ioapic, reg_low) | IOAPIC_MASKED);

    // --- HIGH DWORD: Set destination APIC ID ---
    uint32_t high  = ioapic_read_reg(ioapic, reg_high); // Read existing
    high          &= 0x00FFFFFF;                        // Clear bits 24-31 (destination field)
    high          |= ((uint32_t)apic_id) << 24;         // Set new APIC ID
    ioapic_write_reg(ioapic, reg_high, high);           // Write back

    // --- LOW DWORD: Set vector number and flags ---
    uint32_t low = vector_no | flags;
    ioapic_write_reg(ioapic, reg_low, low);
}

void ioapic_mask_all() {
    for (unsigned i = 0; i < ioapic_count; i++) {
        for (uint32_t j = 0; j < ioapics[i].pins; j++) {
            uint8_t reg_low = IOAPICREDTBL(j);
            ioapic_write_reg(&ioapics[i], reg_low, ioapic_read_reg(&ioapics[i], reg_low) | IOAPIC_MASKED);
        }
    }
}

void enable_ioapic() {
    uint8_t *p   = (uint8_t *)madt_header_global + sizeof(*madt_header_global);
    uint8_t *end = (uint8_t *)madt_header_global + madt_header_global->common.Length;

    while (p + sizeof(acpi_madt_record_t) <= end) {
        acpi_madt_record_t *record = (acpi_madt_record_t *)p;
        if (record->length < 2) break;

        if (record->type == 1) {
            acpi_madt_record_ioapic_t *r = (acpi_madt_record_ioapic_t *)p;
            ioapic_add(r->ioapic_address, r->gsi_base);
        }

        p += record->length;
    }

    if (madt_header_global->flags & 1 /* PCAT_COMPAT */) {
        outb(0x22, 0x70); // select the IOAPIC indirect register
        outb(0x23, 0x01); // sets the IOAPIC indirect register to 1
    }
}