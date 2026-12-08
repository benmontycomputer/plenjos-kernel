#ifndef _PLENJOS_GFX_SHM_H
#define _PLENJOS_GFX_SHM_H 1

#include <stdint.h>

// Layout of the shared memory object a compositor hands to a client that wants to draw into a surface.
//
// The compositor creates the shm object and fills in the header, writing `magic` last. A client maps the object,
// waits for `magic`, draws into the pixels (which start `pixels_offset` bytes into the object) and increments `frame`
// after finishing each frame so the compositor knows to redraw. Everything in the header is owned by the compositor
// except `frame`, which is owned by the client.

#define GFX_SHM_MAGIC 0x53464750u // "PGFS" in memory

#define GFX_SHM_FORMAT_XRGB8888 0 // 0x00RRGGBB, 4 bytes per pixel

typedef struct {
    uint32_t magic;         // GFX_SHM_MAGIC once the rest of the header is valid
    uint32_t width;         // In pixels
    uint32_t height;        // In pixels
    uint32_t stride;        // Bytes per row; may be larger than width * 4
    uint32_t format;        // GFX_SHM_FORMAT_*
    uint32_t pixels_offset; // Bytes from the start of the shm object to the first pixel (page-aligned)
    volatile uint32_t frame; // Incremented by the client after every finished frame
} gfx_shm_header_t;

// Total shm size the compositor must allocate for a surface of the given size
#define GFX_SHM_PIXELS_OFFSET 4096
#define GFX_SHM_SIZE(stride, height) (GFX_SHM_PIXELS_OFFSET + (size_t)(stride) * (size_t)(height))

#endif /* _PLENJOS_GFX_SHM_H */
