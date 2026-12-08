#include "arch/x86_64/acpi/acpi.h"

#include "arch/x86_64/apic/apic.h"
#include "kernel.h"
#include "lib/stdio.h"
#include "lib/string.h"
#include "mm/mm.h"

#include <limine.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// https://wiki.osdev.org/RSDT

// Get RSDP info
__attribute__((used, section(".limine_requests"))) //
static volatile struct limine_rsdp_request rsdp_request = { .id = LIMINE_RSDP_REQUEST, .revision = 0 };

static bool checksum_sdt(ACPISDTHeader_t *tableHeader) {
    unsigned char sum = 0;

    for (uint32_t i = 0; i < tableHeader->Length; i++) {
        sum += ((char *)tableHeader)[i];
    }

    return sum == 0;
}

RSDT_t *rsdt_global = NULL;
XSDT_t *xsdt_global = NULL;
acpi_madt_header_t *madt_header_global;
acpi_fadt_header_t *fadt_header_global;
acpi_hpet_header_t *hpet_header_global;
RSDP_t *rsdp                   = NULL;
RSDP_EXTENDED_t *rsdp_extended = NULL;

bool ps2_detected = false;

static int get_entry_count(void) {
    if (xsdt_global) return (xsdt_global->h.Length - sizeof(xsdt_global->h)) / 8;
    else return (rsdt_global->h.Length - sizeof(rsdt_global->h)) / 4;
}

// Returns the virtual address
void *find_acpi_table(const char *sig) {
    int entries = get_entry_count();

    for (int i = 0; i < entries; i++) {
        ACPISDTHeader_t *h;

        if (xsdt_global) {
            h = phys_to_virt(xsdt_global->PointerToOtherSDT[i]);
        } else {
            h = phys_to_virt(rsdt_global->PointerToOtherSDT[i]);
        }

        if (strncmp(h->Signature, sig, 4) == 0) return (void *)h;
    }

    return NULL;
}

// bool use_xsdt = false;

static void *acpi_map_table_mem(physptr_t phys, size_t size) {
    uint64_t offset = phys & 0xFFF;

    if (!vm_is_mapped(phys_to_virt(phys - offset), kernel_mm)) {
        int res;
        // ACPI tables don't need to be strong uncacheable
        if ((res = vmmap(phys - offset, phys_to_virt(phys - offset), size + offset, VMA_RW | VMA_TYPE_NON_ANON, NULL,
                         kernel_mm))) {
            panic("acpi_map_table_mem(): vmmap failed with error %d!\n", res);
        }
    }

    return phys_to_virt(phys);
}

void acpi_init() {
    if (!rsdp_request.response) {
        panic("Couldn't detect acpi tables. Halt!\n");
    }

    struct limine_rsdp_response *rsdp_resp = rsdp_request.response;

    // if (rsdp->revision == 2) use_xsdt = true;

    rsdp = acpi_map_table_mem(rsdp_resp->address, sizeof(XSDT_t));

    if (rsdp->revision > 0) {
        rsdp_extended = (RSDP_EXTENDED_t *)rsdp;

        xsdt_global = acpi_map_table_mem(rsdp_extended->xsdt_addr, sizeof(XSDT_t));

        if (!checksum_sdt(&(xsdt_global->h))) {
            panic("\nCorrupted xsdt table. Halt!\n");
        }
    } else {
        rsdt_global = acpi_map_table_mem(rsdp->rsdt_addr, sizeof(RSDT_t));

        if (!checksum_sdt(&(rsdt_global->h))) {
            panic("\nCorrupted rsdt table. Halt!\n");
        }
    }

    kout(KERNEL_INFO, "RSDP revision number: %d\n", rsdp->revision);

    int entries = get_entry_count();

    for (int i = 0; i < entries; i++) {
        ACPISDTHeader_t *h;
        if (xsdt_global) {
            h = acpi_map_table_mem(xsdt_global->PointerToOtherSDT[i], sizeof(ACPISDTHeader_t));
        } else {
            h = acpi_map_table_mem(rsdt_global->PointerToOtherSDT[i], sizeof(ACPISDTHeader_t));
        }

        if (!checksum_sdt(h)) {
            panic("Corrupted acpi table. Halt!\n");
        }
    }

    void *apic = find_acpi_table("APIC");

    if (!apic) {
        panic("Couldn't detect MADT table. Halt!\n");
    }

    madt_header_global = (acpi_madt_header_t *)apic;

    // Map the memory for the local apic (each cpu has one, but the address is the same)
    kout(KERNEL_INFO, "lapic addr: %p\n\n", madt_header_global->lapic_address);
    LAPIC_BASE = phys_to_virt(madt_header_global->lapic_address);
    int res    = vmmap(madt_header_global->lapic_address, (void *)LAPIC_BASE, PAGE_LEN,
                       VMA_RW | VMA_UC_STRONG | VMA_TYPE_NON_ANON, NULL, kernel_mm);
    if (res) {
        panic("acpi_init(): vmmap failed with res %d!\n", res);
    }

    void *fapc = find_acpi_table("FACP");

    if (!fapc) {
        panic("Couldn't detect FADT table. Halt!\n");
    }

    fadt_header_global = (acpi_fadt_header_t *)fapc;

    void *hpet = find_acpi_table("HPET");

    if (!hpet) {
        /* WARN, not INFO, because this table should be present on all modern systems and could indicate underlying
         * problems */
        kout(KERNEL_WARN, "No HPET table.\n");
    } else {
        hpet_header_global = (acpi_hpet_header_t *)hpet;
    }

    kout(KERNEL_INFO, "Boot architecture flags: %b\n", fadt_header_global->BootArchitectureFlags);

    if (fadt_header_global->BootArchitectureFlags & 0b10) {
        kout(KERNEL_INFO, "PS/2 Controller detected!\n");

        ps2_detected = true;
    } else {
        kout(KERNEL_INFO, "No PS/2 Controller detected.\n");
    }
}