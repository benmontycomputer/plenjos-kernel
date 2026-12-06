// A first GUI: one window, moved with the arrow keys (hold shift for single pixels) or by dragging its title bar with
// the mouse. Escape or q quits.

#include "fcntl.h"
#include "gfx.h"
#include "plenjos/dev/kbd.h"
#include "plenjos/dev/mouse.h"
#include "stdio.h"
#include "sys/syscall.h"
#include "unistd.h"

#include <stdbool.h>

#define DESKTOP_COLOR     0x2E5C73
#define WINDOW_COLOR      0xE6E6E6
#define TITLE_COLOR       0x3A3A3A
#define TITLE_TEXT_COLOR  0xFFFFFF
#define WINDOW_TEXT_COLOR 0x101010
#define BORDER_COLOR      0x101010

#define CURSOR_OUTLINE_COLOR 0x000000
#define CURSOR_FILL_COLOR    0xFFFFFF
#define CURSOR_PRESSED_COLOR 0xFFE08A

#define TITLE_H   24
#define MOVE_STEP 16

#define MAX_KEYBOARDS 2
#define MAX_MICE      2

typedef struct {
    rect_t frame;
    const char *title;
} window_t;

typedef struct {
    int x, y; // the tip of the arrow
    uint8_t buttons;
    bool visible;
} cursor_t;

// The part of the screen that needs redrawing
typedef struct {
    rect_t rect;
    bool any;
} damage_t;

#define CURSOR_W 12
#define CURSOR_H 16

// 'X' is the outline, '.' is the fill, and anything else is transparent
static const char *const cursor_shape[CURSOR_H] = {
    "X           ",
    "XX          ",
    "X.X         ",
    "X..X        ",
    "X...X       ",
    "X....X      ",
    "X.....X     ",
    "X......X    ",
    "X.......X   ",
    "X........X  ",
    "X.....XXXXX ",
    "X..X..X     ",
    "X.X X..X    ",
    "XX  X..X    ",
    "X    X..X   ",
    "     XXX    ",
};

static cursor_t cursor;

// While the left button is held after clicking the title bar, the window follows the cursor
static bool dragging;
static int grab_x, grab_y; // where in the window the title bar was grabbed

static void damage_add(damage_t *damage, rect_t r) {
    damage->rect = damage->any ? rect_union(damage->rect, r) : r;
    damage->any  = true;
}

static rect_t cursor_rect(void) {
    return (rect_t) { cursor.x, cursor.y, CURSOR_W, CURSOR_H };
}

static bool point_in_rect(int x, int y, rect_t r) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static void draw_window(const window_t *win) {
    rect_t f = win->frame;

    gfx_fill_rect(f, BORDER_COLOR);
    gfx_fill_rect((rect_t) { f.x + 1, f.y + 1, f.w - 2, TITLE_H - 1 }, TITLE_COLOR);
    gfx_fill_rect((rect_t) { f.x + 1, f.y + TITLE_H, f.w - 2, f.h - TITLE_H - 1 }, WINDOW_COLOR);

    gfx_text(f.x + 8, f.y + (TITLE_H - GFX_FONT_H) / 2, win->title, TITLE_TEXT_COLOR);
    gfx_text(f.x + 12, f.y + TITLE_H + 12, "Drag the title bar or use the arrow keys.", WINDOW_TEXT_COLOR);
    gfx_text(f.x + 12, f.y + TITLE_H + 12 + GFX_FONT_H, "Press Escape or q to quit.", WINDOW_TEXT_COLOR);
}

static void draw_cursor(void) {
    uint32_t fill = (cursor.buttons & MOUSE_BUTTON_LEFT) ? CURSOR_PRESSED_COLOR : CURSOR_FILL_COLOR;

    for (int y = 0; y < CURSOR_H; y++) {
        for (int x = 0; x < CURSOR_W; x++) {
            char c = cursor_shape[y][x];
            if (c == 'X') {
                gfx_pixel(cursor.x + x, cursor.y + y, CURSOR_OUTLINE_COLOR);
            } else if (c == '.') {
                gfx_pixel(cursor.x + x, cursor.y + y, fill);
            }
        }
    }
}

// Redraws everything inside the damaged area, back to front, then shows it
static void redraw(const window_t *win, rect_t damage) {
    gfx_set_clip(damage);

    gfx_fill_rect(gfx_screen(), DESKTOP_COLOR);
    draw_window(win);
    if (cursor.visible) draw_cursor();

    gfx_present(damage);
}

// Moves the window, keeping all of it on the screen. This doesn't redraw.
static void set_window_pos(window_t *win, int x, int y) {
    rect_t screen = gfx_screen();

    if (x > screen.w - win->frame.w) x = screen.w - win->frame.w;
    if (y > screen.h - win->frame.h) y = screen.h - win->frame.h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    win->frame.x = x;
    win->frame.y = y;
}

static void move_window(window_t *win, int dx, int dy) {
    rect_t old = win->frame;

    set_window_pos(win, old.x + dx, old.y + dy);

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

// Mouse events are relative movements plus the state of all the buttons. This doesn't redraw; it adds to damage.
static void handle_mouse(window_t *win, mouse_event_t event, damage_t *damage) {
    rect_t screen = gfx_screen();

    damage_add(damage, cursor_rect()); // where the cursor was

    cursor.x += event.dx;
    cursor.y += event.dy;
    if (cursor.x < 0) cursor.x = 0;
    if (cursor.y < 0) cursor.y = 0;
    if (cursor.x > screen.w - 1) cursor.x = screen.w - 1;
    if (cursor.y > screen.h - 1) cursor.y = screen.h - 1;

    bool was_down  = cursor.buttons & MOUSE_BUTTON_LEFT;
    bool down      = event.buttons & MOUSE_BUTTON_LEFT;
    cursor.buttons = event.buttons;

    if (down && !was_down) {
        rect_t title = { win->frame.x, win->frame.y, win->frame.w, TITLE_H };
        if (point_in_rect(cursor.x, cursor.y, title)) {
            dragging = true;
            grab_x   = cursor.x - win->frame.x;
            grab_y   = cursor.y - win->frame.y;
        }
    } else if (!down) {
        dragging = false;
    }

    if (dragging) {
        rect_t old = win->frame;

        set_window_pos(win, cursor.x - grab_x, cursor.y - grab_y);

        damage_add(damage, old);
        damage_add(damage, win->frame);
    }

    damage_add(damage, cursor_rect()); // where it is now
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

    // Read every mouse too. The GUI still works with the keyboard alone if there isn't one.
    static const char *const mouse_paths[MAX_MICE] = { "/dev/mouse0", "/dev/mouse1" };
    int mice[MAX_MICE];
    int mouse_count = 0;

    for (int i = 0; i < MAX_MICE; i++) {
        int fd = open(mouse_paths[i], O_RDONLY);
        if (fd >= 0) {
            mice[mouse_count++] = fd;
        }
    }

    // Discard events from before we started
    mouse_event_t mouse_event;
    for (int i = 0; i < mouse_count; i++) {
        while (read(mice[i], &mouse_event, sizeof(mouse_event)) == (ssize_t)sizeof(mouse_event)) {}
    }

    if (gfx_init()) {
        return 1;
    }

    window_t win = { .frame = { 160, 120, 360, 180 }, .title = "Hello, plenjOS" };

    cursor.x       = gfx_screen().w / 2;
    cursor.y       = gfx_screen().h / 2;
    cursor.visible = mouse_count > 0;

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

        // Handle everything the mice have for us, then redraw just once
        damage_t damage = { 0 };
        for (int i = 0; i < mouse_count; i++) {
            while (read(mice[i], &mouse_event, sizeof(mouse_event)) == (ssize_t)sizeof(mouse_event)) {
                got_event = true;
                handle_mouse(&win, mouse_event, &damage);
            }
        }
        if (damage.any) {
            redraw(&win, damage.rect);
        }

        if (!got_event) {
            syscall_sleep(10); // TODO: use poll() once we have it
        }
    }

    gfx_shutdown();

    for (int i = 0; i < keyboard_count; i++) {
        close(keyboards[i]);
    }
    for (int i = 0; i < mouse_count; i++) {
        close(mice[i]);
    }

    return 0;
}
