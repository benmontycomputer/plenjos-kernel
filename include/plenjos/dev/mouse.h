#pragma once

#include "stdint.h"

#define MOUSE_BUFFER_SIZE 128

// Bits in mouse_event_t.buttons, which holds the state of every button (not just the one that changed)
#define MOUSE_BUTTON_LEFT   0x01
#define MOUSE_BUTTON_RIGHT  0x02
#define MOUSE_BUTTON_MIDDLE 0x04

// dx and dy are movements since the last event; positive dy is down the screen
typedef struct {
    uint8_t buttons;
    int dx;
    int dy;
} mouse_event_t;