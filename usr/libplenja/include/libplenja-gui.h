#ifndef LIBPLENJA_GUI_H
#define LIBPLENJA_GUI_H

#include "plenjos/gfx_shm.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GUI_FONT_W 8
#define GUI_FONT_H 16

typedef struct {
    volatile gfx_shm_header_t *hdr;
    uint32_t *pixels;
    int width, height; // In pixels
    size_t stride;     // Bytes per row
} gui_surface_t;

int gui_open(gui_surface_t *surface, int shm_id);
void gui_close(gui_surface_t *surface);

void gui_fill_rect(gui_surface_t *surface, int x, int y, int w, int h, uint32_t color);

// (x, y) is the top left of the character. Doesn't fill bg
void gui_draw_char(gui_surface_t *surface, int x, int y, char c, uint32_t color);
void gui_draw_text(gui_surface_t *surface, int x, int y, const char *str, uint32_t color, bool wrap);

// Tells the compositor that a frame is finished
void gui_present(gui_surface_t *surface);

bool gui_poll_event(gui_surface_t *s, gfx_event_t *out);

#endif