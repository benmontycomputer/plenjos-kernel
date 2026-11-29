#pragma once

#include <stddef.h>
#include <stdint.h>

// This is header-only because these functions are all inline for performance

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %w1, %b0" : "=a"(ret) : "Nd"(port) : "memory");
    return ret;
}
static inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %b0, %w1" : : "a"(val), "Nd"(port) : "memory");
    /* There's an outb %al, $imm8 encoding, for compile-time constant port
     * numbers that fit in 8b. (N constraint). Wider immediate constants would
     * be truncated at assemble-time (e.g. "i" constraint). The  outb  %al, %dx
     * encoding is the only option for all other cases. %1 expands to %dx
     * because  port  is a uint16_t.  %w1 could be used if we had the port
     * number a wider C type */
}

static inline uint16_t inw(uint16_t port) {
    uint16_t value;
    asm volatile("inw %w1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}
static inline void outw(uint16_t port, uint16_t value) {
    asm volatile("outw %0, %w1" : : "a"(value), "Nd"(port) : "memory");
}

static inline void insw_rep(uint16_t port, void *buf, size_t words) {
    asm volatile("rep insw" : "+D"(buf), "+c"(words) : "d"(port) : "memory");
}
static inline void outsw_rep(uint16_t port, const void *buf, size_t words) {
    asm volatile("rep outsw" : "+S"(buf), "+c"(words) : "d"(port) : "memory");
}

// 32-bit read
static inline uint32_t inl(uint16_t port) {
    uint32_t value;
    asm volatile("inl %w1, %0" : "=a"(value) : "Nd"(port) : "memory");
    return value;
}
// 32-bit write
static inline void outl(uint16_t port, uint32_t value) {
    asm volatile("outl %0, %w1" : : "a"(value), "Nd"(port) : "memory");
}

static inline void io_wait(void) {
    outb(0x80, 0);
}