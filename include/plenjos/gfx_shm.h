#ifndef _PLENJOS_GFX_SHM_H
#define _PLENJOS_GFX_SHM_H 1

#include "plenjos/dev/kbd.h"

#include <stdint.h>

typedef uint32_t gfx_shm_format_t;
#define GFX_SHM_MAGIC 0x53464750u // PGFS

#define GFX_SHM_FORMAT_XRGB8888 0 // 0x00RRGGBB, 4 bpp

#define GFX_EVENTS   64 // Power of 2
#define GFX_EV_KEY   1U
#define GFX_EV_MOUSE 2U

typedef struct {
    uint32_t type; // GFX_EV_KEY or GFX_EV_MOUSE
    int32_t x, y;  // mouse pos in window
    uint32_t buttons;
    kbd_event_t key;
} gfx_event_t;

// head is written only by server; tail only by client
typedef struct {
    uint32_t head;
    uint32_t tail;
    gfx_event_t events[GFX_EVENTS];
} gfx_event_ring_t;

typedef struct {
    uint32_t magic; // Set last
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    gfx_shm_format_t format;
    uint32_t pixels_offset;  // Offset from start of shm region to first pixel (page-aligned)
    volatile uint32_t frame; // Client increments after finishing a frame
    gfx_event_ring_t events;
} gfx_shm_header_t;

// Total shm size the compositor must allocate for a surface of the given size
#define GFX_SHM_PIXELS_OFFSET        4096
#define GFX_SHM_SIZE(stride, height) (GFX_SHM_PIXELS_OFFSET + (size_t)(stride) * (size_t)(height))

#endif