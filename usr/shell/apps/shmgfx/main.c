#include "libplenja.h"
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

    gui_surface_t surface;
    int res = gui_open(&surface, shm_id);
    if (res) {
        printf("%s: gui_open() failed with res %d\n", argv[0] ? argv[0] : "shmgfx", shm_id);
        return 1;
    }

    // Copy it once; none of these fields change under us except frame, which only we write
    gfx_shm_header_t info = { .magic         = surface.hdr->magic,
                              .width         = surface.hdr->width,
                              .height        = surface.hdr->height,
                              .stride        = surface.hdr->stride,
                              .format        = surface.hdr->format,
                              .pixels_offset = surface.hdr->pixels_offset };

    if (info.format != GFX_SHM_FORMAT_XRGB8888 || info.stride < info.width * sizeof(uint32_t) || info.width == 0
        || info.height == 0 || info.pixels_offset < sizeof(gfx_shm_header_t)) {
        printf("shmgfx: unsupported surface (%ux%u, stride %u, format %u)\n", info.width, info.height, info.stride,
               info.format);
        gui_close(&surface);
        return 1;
    }

    uint8_t *pixels = (uint8_t *)surface.hdr + info.pixels_offset;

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
                gui_close(&surface);
                return 1;
            }
        }

        // Tell the compositor the frame is complete
        __atomic_fetch_add(&surface.hdr->frame, 1, __ATOMIC_RELEASE);

        syscall_sleep(FRAME_MS);
    }

    gui_close(&surface);

    printf("shmgfx: done\n");
    return 0;
}
