#pragma once

#include <stddef.h>
#include <stdint.h>

// Drawing goes into a back buffer in normal memory; gfx_present() copies finished areas to the screen

typedef struct {
    int x, y, w, h;
} rect_t;

#define GFX_FONT_W 8
#define GFX_FONT_H 16

// Returns 0 on success. This takes over the whole screen.
int gfx_init(void);
void gfx_shutdown(void);

rect_t gfx_screen(void);

// All drawing is limited to the clip rect (which is itself limited to the screen)
void gfx_set_clip(rect_t clip);

// Colors are 0xRRGGBB
void gfx_fill_rect(rect_t r, uint32_t color);
void gfx_pixel(int x, int y, uint32_t color);
void gfx_text(int x, int y, const char *str, uint32_t color);

// Copies a w x h block of pixels (rows src_stride bytes apart) into the back buffer with its top left at (x, y)
void gfx_blit(int x, int y, int w, int h, const uint32_t *src, size_t src_stride);

void gfx_present(rect_t r);

// The overlap of a and b; its width and height are 0 if there is none
rect_t rect_intersect(rect_t a, rect_t b);

// The smallest rect containing both a and b
rect_t rect_union(rect_t a, rect_t b);
