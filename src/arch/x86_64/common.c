#include "arch/x86_64/common.h"

#include "arch/x86_64/acpi/acpi.h"
#include "arch/x86_64/apic/apic.h"
#include "arch/x86_64/apic/ioapic.h"
#include "arch/x86_64/cpuid/cpuid.h"
#include "arch/x86_64/gdt/gdt.h"
#include "arch/x86_64/idt.h"
#include "arch/x86_64/irq.h"
#include "arch/x86_64/pic/pic.h"
#include "cpu/cpu.h"
#include "lib/stdio.h"
#include "memory/detect.h"
#include "proc/scheduler.h"
#include "timer/pit.h"

#include <stdint.h>

void init_x86_64() {
    write_tsc_aux(0);

    idt_init();

    setup_bs_gs_base();
    gdt_tss_init();
    acpi_init();

    enable_apic();
    enable_ioapic();
    kout(KERNEL_INFO, "ioapic enabled.\n");

    ioapic_mask_all();
    PIC_remap(0x40, 0x48); // Map to bases that no handlers use
    asm volatile("sti");

    are_interrupts_enabled() ? kout(KERNEL_INFO, "Interrupts confirmed enabled.\n")
                             : kout(KERNEL_WARN, "Couldn't confirm interrupts enabled.\n");

    is_apic_enabled() ? kout(KERNEL_INFO, "APIC confirmed enabled.\n")
                      : kout(KERNEL_WARN, "Couldn't confirm APIC enabled.\n");

    pit_init();
    apic_calibrate_timer();
    apic_start_timer();

    kout(KERNEL_INFO, "Started BSP APIC timer.\n");

    irq_set_handler(IPI_TLB_SHOOTDOWN_IRQ, &ipi_tlb_shootdown_routine, NULL);
    irq_set_handler(IPI_TLB_FLUSH_IRQ, &ipi_tlb_flush_routine, NULL);
    irq_set_handler(IPI_KILL_IRQ, &ipi_kill_routine, NULL);
    irq_set_handler(IPI_WAKEUP_IRQ, &ipi_wakeup_routine, NULL);

    // ReadRegister(0x60);
}

bool are_interrupts_enabled() {
    unsigned long flags;
    asm volatile("pushf\n\t"
                 "pop %0"
                 : "=g"(flags));
    return flags & (1 << 9);
}