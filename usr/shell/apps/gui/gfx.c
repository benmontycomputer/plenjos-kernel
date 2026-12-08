#include "gfx.h"

#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "uconsole.h"

// A PSF1 font (a 4-byte header followed by 256 glyphs of GFX_FONT_H bytes each), embedded by the makefile
extern const uint8_t _binary_ter_v16b_psf_start[];

#define PSF1_HEADER_LEN 4

static uint32_t *back; // one uint32_t per pixel
static rect_t clip;

static int max_int(int a, int b) {
    return a > b ? a : b;
}

static int min_int(int a, int b) {
    return a < b ? a : b;
}

// The overlap of a and b; its width and height are 0 if there is none
static rect_t rect_intersect(rect_t a, rect_t b) {
    int x0 = max_int(a.x, b.x);
    int y0 = max_int(a.y, b.y);
    int x1 = min_int(a.x + a.w, b.x + b.w);
    int y1 = min_int(a.y + a.h, b.y + b.h);

    return (rect_t) { x0, y0, max_int(x1 - x0, 0), max_int(y1 - y0, 0) };
}

rect_t rect_union(rect_t a, rect_t b) {
    int x0 = min_int(a.x, b.x);
    int y0 = min_int(a.y, b.y);
    int x1 = max_int(a.x + a.w, b.x + b.w);
    int y1 = max_int(a.y + a.h, b.y + b.h);

    return (rect_t) { x0, y0, x1 - x0, y1 - y0 };
}

rect_t gfx_screen(void) {
    return (rect_t) { 0, 0, fb_width, fb_height };
}

int gfx_init(void) {
    if (!fb || fb_bytes_per_pixel != 4) {
        printf("gfx_init: need a 32-bit framebuffer\n");
        return -1;
    }

    back = malloc((size_t)fb_width * (size_t)fb_height * sizeof(uint32_t));
    if (!back) {
        printf("gfx_init: couldn't allocate the back buffer\n");
        return -1;
    }

    // TODO: have the kernel stop drawing the console while we own the screen
    setcursor(false);
    clip = gfx_screen();

    return 0;
}

void gfx_shutdown(void) {
    free(back);
    back = NULL;

    clear();
    setcursor(true);
}

void gfx_set_clip(rect_t new_clip) {
    clip = rect_intersect(new_clip, gfx_screen());
}

void gfx_fill_rect(rect_t r, uint32_t color) {
    r = rect_intersect(r, clip);

    for (int y = r.y; y < r.y + r.h; y++) {
        uint32_t *row = back + (size_t)y * fb_width;
        for (int x = r.x; x < r.x + r.w; x++) {
            row[x] = color;
        }
    }
}

void gfx_pixel(int x, int y, uint32_t color) {
    if (x < clip.x || y < clip.y || x >= clip.x + clip.w || y >= clip.y + clip.h) {
        return;
    }

    back[(size_t)y * fb_width + x] = color;
}

static void gfx_char(int x, int y, unsigned char c, uint32_t color) {
    const uint8_t *glyph = _binary_ter_v16b_psf_start + PSF1_HEADER_LEN + (size_t)c * GFX_FONT_H;
    rect_t area          = rect_intersect((rect_t) { x, y, GFX_FONT_W, GFX_FONT_H }, clip);

    for (int py = area.y; py < area.y + area.h; py++) {
        uint8_t bits = glyph[py - y]; // the most significant bit is the leftmost pixel
        for (int px = area.x; px < area.x + area.w; px++) {
            if (bits & (0x80 >> (px - x))) {
                back[(size_t)py * fb_width + px] = color;
            }
        }
    }
}

void gfx_text(int x, int y, const char *str, uint32_t color) {
    for (; *str; str++, x += GFX_FONT_W) {
        gfx_char(x, y, (unsigned char)*str, color);
    }
}

void gfx_blit(int x, int y, int w, int h, const uint32_t *src, size_t src_stride) {
    rect_t area = rect_intersect((rect_t) { x, y, w, h }, clip);

    for (int py = area.y; py < area.y + area.h; py++) {
        const uint8_t *src_row = (const uint8_t *)src + (size_t)(py - y) * src_stride;

        memcpy(back + (size_t)py * fb_width + area.x, src_row + (size_t)(area.x - x) * sizeof(uint32_t),
               (size_t)area.w * sizeof(uint32_t));
    }
}

void gfx_present(rect_t r) {
    r = rect_intersect(r, gfx_screen());

    for (int y = r.y; y < r.y + r.h; y++) {
        memcpy(fb + (size_t)y * fb_scanline + (size_t)r.x * sizeof(uint32_t), back + (size_t)y * fb_width + r.x,
               (size_t)r.w * sizeof(uint32_t));
    }
}
