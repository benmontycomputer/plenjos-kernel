#pragma once

#include <stdint.h>

#define IOAPIC_MASKED (1u << 16)

void enable_ioapic(void);

void ioapic_route_gsi(uint32_t gsi, uint8_t apic_id, uint8_t vector_no, uint32_t flags);

void ioapic_mask_all(void);