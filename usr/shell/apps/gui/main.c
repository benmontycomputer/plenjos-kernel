// A first GUI: one window, moved with the arrow keys (hold shift for single pixels). Escape or q quits.

#include "gfx.h"

#include "fcntl.h"
#include "stdio.h"
#include "sys/syscall.h"
#include "unistd.h"

#include "plenjos/dev/kbd.h"

#include <stdbool.h>

#define DESKTOP_COLOR     0x2E5C73
#define WINDOW_COLOR      0xE6E6E6
#define TITLE_COLOR       0x3A3A3A
#define TITLE_TEXT_COLOR  0xFFFFFF
#define WINDOW_TEXT_COLOR 0x101010
#define BORDER_COLOR      0x101010

#define TITLE_H   24
#define MOVE_STEP 16

#define MAX_KEYBOARDS 2

typedef struct {
    rect_t frame;
    const char *title;
} window_t;

static void draw_window(const window_t *win) {
    rect_t f = win->frame;

    gfx_fill_rect(f, BORDER_COLOR);
    gfx_fill_rect((rect_t) { f.x + 1, f.y + 1, f.w - 2, TITLE_H - 1 }, TITLE_COLOR);
    gfx_fill_rect((rect_t) { f.x + 1, f.y + TITLE_H, f.w - 2, f.h - TITLE_H - 1 }, WINDOW_COLOR);

    gfx_text(f.x + 8, f.y + (TITLE_H - GFX_FONT_H) / 2, win->title, TITLE_TEXT_COLOR);
    gfx_text(f.x + 12, f.y + TITLE_H + 12, "Arrow keys move this window.", WINDOW_TEXT_COLOR);
    gfx_text(f.x + 12, f.y + TITLE_H + 12 + GFX_FONT_H, "Press Escape or q to quit.", WINDOW_TEXT_COLOR);
}

// Redraws everything inside the damaged area, back to front, then shows it
static void redraw(const window_t *win, rect_t damage) {
    gfx_set_clip(damage);

    gfx_fill_rect(gfx_screen(), DESKTOP_COLOR);
    draw_window(win);

    gfx_present(damage);
}

static void move_window(window_t *win, int dx, int dy) {
    rect_t old    = win->frame;
    rect_t screen = gfx_screen();

    int x = old.x + dx;
    int y = old.y + dy;

    // Keep the whole window on the screen
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > screen.w - old.w) x = screen.w - old.w;
    if (y > screen.h - old.h) y = screen.h - old.h;

    win->frame.x = x;
    win->frame.y = y;

    redraw(win, rect_union(old, win->frame));
}

// Returns false if the program should quit
static bool handle_key(window_t *win, kbd_event_t event) {
    if (event.state == KEY_RELEASED) {
        return true;
    }

    int step = (event.mods & KBD_MOD_SHIFT) ? 1 : MOVE_STEP;

    switch ((int)event.code) {
    case KEY_ESC:
    case KEY_Q:
        return false;
    case KEY_LEFT:
        move_window(win, -step, 0);
        break;
    case KEY_RIGHT:
        move_window(win, step, 0);
        break;
    case KEY_UP:
        move_window(win, 0, -step);
        break;
    case KEY_DOWN:
        move_window(win, 0, step);
        break;
    default:
        break;
    }

    return true;
}

int main(void) {
    // Read every keyboard, as we don't know which one is in use
    static const char *const keyboard_paths[MAX_KEYBOARDS] = { "/dev/kbd0", "/dev/kbd1" };
    int keyboards[MAX_KEYBOARDS];
    int keyboard_count = 0;

    for (int i = 0; i < MAX_KEYBOARDS; i++) {
        int fd = open(keyboard_paths[i], O_RDONLY);
        if (fd >= 0) {
            keyboards[keyboard_count++] = fd;
        }
    }

    if (!keyboard_count) {
        printf("gui: no keyboard found\n");
        return 1;
    }

    // Discard events from before we started, such as releasing the enter key
    kbd_event_t event;
    for (int i = 0; i < keyboard_count; i++) {
        while (read(keyboards[i], &event, sizeof(event)) == (ssize_t)sizeof(event)) {}
    }

    if (gfx_init()) {
        return 1;
    }

    window_t win = { .frame = { 160, 120, 360, 180 }, .title = "Hello, plenjOS" };
    redraw(&win, gfx_screen());

    bool running = true;
    while (running) {
        bool got_event = false;

        for (int i = 0; i < keyboard_count && running; i++) {
            // Reading a keyboard doesn't block; it returns 0 if there are no events
            if (read(keyboards[i], &event, sizeof(event)) == (ssize_t)sizeof(event)) {
                got_event = true;
                running   = handle_key(&win, event);
            }
        }

        if (!got_event) {
            syscall_sleep(10); // TODO: use poll() once we have it
        }
    }

    gfx_shutdown();

    for (int i = 0; i < keyboard_count; i++) {
        close(keyboards[i]);
    }

    return 0;
}
