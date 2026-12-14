#include "libplenja-gui.h"

#include "plenjos/dev/kbd.h"
#include "sys/syscall.h"

extern const uint8_t _binary_ter_v16b_psf_start[] __attribute__((visibility("hidden")));

#define PSF1_HEADER_LEN 4
#define HEADER_WAIT_MS  5000

static uint32_t *row_at(const gui_surface_t *surface, int y) {
    return (uint32_t *)((uint8_t *)surface->pixels + (size_t)y * surface->stride);
}

// Map object, wait for magic, and then go
int gui_open(gui_surface_t *surface, int shm_id) {
    volatile gfx_shm_header_t *hdr = syscall_shm_map(shm_id, NULL, SYSCALL_MEMMAP_FLAG_WR);
    if (!hdr) return -1;

    for (int waited = 0; __atomic_load_n(&hdr->magic, __ATOMIC_ACQUIRE) != GFX_SHM_MAGIC; waited += 10) {
        if (waited >= HEADER_WAIT_MS) goto fail;
        syscall_sleep(10);
    }

    uint32_t width = hdr->width, height = hdr->height, stride = hdr->stride;
    uint32_t offset = hdr->pixels_offset;
    if (hdr->format != GFX_SHM_FORMAT_XRGB8888 || width == 0 || height == 0 || width > INT32_MAX / 4
        || height > INT32_MAX || stride < width * 4 || offset < sizeof(gfx_shm_header_t)) {
        goto fail;
    }

    surface->hdr    = hdr;
    surface->pixels = (uint32_t *)((uint8_t *)hdr + offset);
    surface->width  = (int)width;
    surface->height = (int)height;
    surface->stride = stride;
    return 0;

fail:
    syscall_shm_unmap((void *)hdr);
    return -1;
}

void gui_close(gui_surface_t *surface) {
    syscall_shm_unmap((void *)surface->hdr);
    surface->hdr    = NULL;
    surface->pixels = NULL;
}

void gui_fill_rect(gui_surface_t *surface, int x, int y, int w, int h, uint32_t color) {
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > surface->width ? surface->width : x + w;
    int y1 = y + h > surface->height ? surface->height : y + h;

    for (int py = y0; py < y1; py++) {
        uint32_t *row = row_at(surface, py);
        for (int px = x0; px < x1; px++) row[px] = color;
    }
}

void gui_draw_char(gui_surface_t *surface, int x, int y, char c, uint32_t color) {
    const uint8_t *glyph = _binary_ter_v16b_psf_start + PSF1_HEADER_LEN + (size_t)(unsigned char)c * GUI_FONT_H;

    for (int gy = 0; gy < GUI_FONT_H; gy++) {
        if (y + gy < 0 || y + gy >= surface->height) continue;

        uint32_t *row = row_at(surface, y + gy);
        for (int gx = 0; gx < GUI_FONT_W; gx++) {
            // MSB = leftmost pixel
            if (x + gx < 0 || x + gx >= surface->width || !(glyph[gy] & (0x80 >> gx))) continue;
            row[x + gx] = color;
        }
    }
}

void gui_draw_text(gui_surface_t *surface, int x, int y, const char *str, uint32_t color, bool wrap) {
    for (int cx = x; *str; str++) {
        if (*str == '\n') {
            cx  = x;
            y  += GUI_FONT_H;
            continue;
        } else if (wrap && cx >= surface->width) {
            cx = 0;
            y += GUI_FONT_H;
        }

        gui_draw_char(surface, cx, y, *str, color);
        cx += GUI_FONT_W;
    }
}

void gui_present(gui_surface_t *surface) {
    __atomic_fetch_add(&surface->hdr->frame, 1, __ATOMIC_RELEASE);
}

bool gui_poll_event(gui_surface_t *s, gfx_event_t *out) {
    volatile gfx_event_ring_t *r = &s->hdr->events;
    uint32_t tail                = r->tail;
    if (tail == __atomic_load_n(&r->head, __ATOMIC_ACQUIRE)) return false;

    *out = r->events[tail % GFX_EVENTS];
    __atomic_store_n(&r->tail, tail + 1, __ATOMIC_RELEASE); // free the slot after copying
    return true;
}