// Test client for shared memory. It maps the surface a compositor shares with it (see plenjos/gfx_shm.h), waits for the
// compositor to publish the surface header, and then animates a pattern into the pixels, bumping the header's frame
// counter after each frame. The compositor owns the shm object; nothing here creates it.

#include "plenjos/gfx_shm.h"
#include "plenjos/syscall.h"
#include "stdio.h"
#include "sys/syscall.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#define FRAMES         300
#define FRAME_MS       16
#define HEADER_WAIT_MS 5000

static uint32_t pattern(uint32_t x, uint32_t y, uint32_t t) {
    uint32_t r = (x + t) & 0xFF;
    uint32_t g = (y + t * 2) & 0xFF;
    uint32_t b = ((x ^ y) + t * 3) & 0xFF;

    return (r << 16) | (g << 8) | b;
}

static uint32_t *pixel_at(uint8_t *pixels, const gfx_shm_header_t *hdr, uint32_t x, uint32_t y) {
    return (uint32_t *)(pixels + (size_t)y * hdr->stride + (size_t)x * sizeof(uint32_t));
}

int main(int argc, char **argv) {
    int shm_id = atoi(argv[1]);

    volatile gfx_shm_header_t *hdr = syscall_shm_map(shm_id, NULL, SYSCALL_MEMMAP_FLAG_WR);
    if (!hdr) {
        printf("shmgfx: syscall_shm_map(%d) failed\n", shm_id);
        return 1;
    }

    // The compositor writes the magic last, so wait until it is there
    uint32_t waited = 0;
    while (hdr->magic != GFX_SHM_MAGIC) {
        if (waited >= HEADER_WAIT_MS) {
            printf("shmgfx: timed out waiting for the compositor to publish shm %d\n", shm_id);
            syscall_shm_unmap((void *)hdr);
            return 1;
        }
        syscall_sleep(10);
        waited += 10;
    }

    // Copy it once; none of these fields change under us except frame, which only we write
    gfx_shm_header_t info = { .magic         = hdr->magic,
                              .width         = hdr->width,
                              .height        = hdr->height,
                              .stride        = hdr->stride,
                              .format        = hdr->format,
                              .pixels_offset = hdr->pixels_offset };

    if (info.format != GFX_SHM_FORMAT_XRGB8888 || info.stride < info.width * sizeof(uint32_t) || info.width == 0
        || info.height == 0 || info.pixels_offset < sizeof(gfx_shm_header_t)) {
        printf("shmgfx: unsupported surface (%ux%u, stride %u, format %u)\n", info.width, info.height, info.stride,
               info.format);
        syscall_shm_unmap((void *)hdr);
        return 1;
    }

    uint8_t *pixels = (uint8_t *)hdr + info.pixels_offset;

    printf("shmgfx: mapped shm %d at %p (%ux%u, stride %u)\n", shm_id, (void *)hdr, info.width, info.height,
           info.stride);

    for (uint32_t t = 0; true; t++) {
        for (uint32_t y = 0; y < info.height; y++) {
            for (uint32_t x = 0; x < info.width; x++) {
                *pixel_at(pixels, &info, x, y) = pattern(x, y, t);
            }
        }

        // The first frame also checks that what we wrote reads back, which exercises the lazily mapped shm pages
        if (t == 0) {
            bool ok = true;
            for (uint32_t y = 0; y < info.height && ok; y += 17) {
                for (uint32_t x = 0; x < info.width; x += 13) {
                    if (*(volatile uint32_t *)pixel_at(pixels, &info, x, y) != pattern(x, y, 0)) {
                        printf("shmgfx: mismatch at (%u, %u)\n", x, y);
                        ok = false;
                        break;
                    }
                }
            }
            printf("shmgfx: readback %s\n", ok ? "ok" : "FAILED");
            if (!ok) {
                syscall_shm_unmap((void *)hdr);
                return 1;
            }
        }

        // Tell the compositor the frame is complete
        __atomic_fetch_add(&hdr->frame, 1, __ATOMIC_RELEASE);

        syscall_sleep(FRAME_MS);
    }

    syscall_shm_unmap((void *)hdr);

    printf("shmgfx: done\n");
    return 0;
}
