// A first GUI: one window, moved with the arrow keys (hold shift for single pixels) or by dragging its title bar with
// the mouse. Escape or q quits.
//
// The window's contents come from a shared memory surface (see plenjos/gfx_shm.h): the GUI creates the shm object,
// publishes a header, and shows whatever a client draws into it. Run with -s to have the GUI start /bin/shmgfx as a
// client.

#include "fcntl.h"
#include "gfx.h"
#include "plenjos/dev/kbd.h"
#include "plenjos/dev/mouse.h"
#include "plenjos/gfx_shm.h"
#include "stdio.h"
#include "string.h"
#include "sys/syscall.h"
#include "unistd.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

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

// The size of the surface a client draws into, which is also the size of the window's contents
#define SURFACE_W 320
#define SURFACE_H 160

#define MAX_KEYBOARDS 2
#define MAX_MICE      2

typedef struct window window_t;
struct window {
    rect_t frame;
    const char *title;
    int master;
    volatile gfx_shm_header_t *surface_hdr;
    uint32_t *surface_pixels;
    uint32_t surface_last_frame;
    int surface_id;
    window_t *prev;
    window_t *next;
};

static window_t *windows_head;
static window_t *windows_tail;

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
    "X           ", "XX          ", "X.X         ", "X..X        ", "X...X       ", "X....X      ",
    "X.....X     ", "X......X    ", "X.......X   ", "X........X  ", "X.....XXXXX ", "X..X..X     ",
    "X.X X..X    ", "XX  X..X    ", "X    X..X   ", "     XXX    ",
};

static cursor_t cursor;

// The client's surface; NULL while there isn't one
/* static volatile gfx_shm_header_t *surface_hdr;
static const uint32_t *surface_pixels;
static uint32_t surface_last_frame; */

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

// The part of the window a client draws into
static rect_t window_client(const window_t *win) {
    return (rect_t) { win->frame.x + 1, win->frame.y + TITLE_H, win->frame.w - 2, win->frame.h - TITLE_H - 1 };
}

static void draw_window(const window_t *win) {
    rect_t f      = win->frame;
    rect_t client = window_client(win);

    gfx_fill_rect(f, BORDER_COLOR);
    gfx_fill_rect((rect_t) { f.x + 1, f.y + 1, f.w - 2, TITLE_H - 1 }, TITLE_COLOR);
    gfx_fill_rect(client, WINDOW_COLOR);

    gfx_text(f.x + 8, f.y + (TITLE_H - GFX_FONT_H) / 2, win->title, TITLE_TEXT_COLOR);

    if (win->surface_pixels) {
        gfx_blit(client.x, client.y, client.w, client.h, win->surface_pixels, win->surface_hdr->stride);
    } else {
        gfx_text(f.x + 12, f.y + TITLE_H + 12, "Drag the title bar or use the arrow keys.", WINDOW_TEXT_COLOR);
        gfx_text(f.x + 12, f.y + TITLE_H + 12 + GFX_FONT_H, "Press Escape or q to quit.", WINDOW_TEXT_COLOR);
    }
}

// Creates the shm object clients draw into. This doesn't map it: forking while it is mapped isn't supported yet.
static int surface_create(void) {
    int id = syscall_shm_alloc(GFX_SHM_SIZE(SURFACE_W * sizeof(uint32_t), SURFACE_H), 0); // Others may write
    if (id < 0) {
        printf("gui: couldn't create the surface (res %d); continuing without one\n", id);
        return id;
    }

    return id;
}

// Does NOT unmap
static int surface_destroy(int surface_id) {
    return syscall_shm_free(surface_id);
}

// Maps the shm object and publishes the header; clients wait for the magic, which is written last
static int surface_publish(int id, window_t *win) {
    volatile gfx_shm_header_t *hdr = syscall_shm_map(id, NULL, SYSCALL_MEMMAP_FLAG_WR);
    if (!hdr) {
        printf("gui: couldn't map the surface; continuing without one\n");
        return 1;
    }

    hdr->width         = SURFACE_W;
    hdr->height        = SURFACE_H;
    hdr->stride        = SURFACE_W * sizeof(uint32_t);
    hdr->format        = GFX_SHM_FORMAT_XRGB8888;
    hdr->pixels_offset = GFX_SHM_PIXELS_OFFSET;
    hdr->frame         = 0;
    __atomic_store_n(&hdr->magic, GFX_SHM_MAGIC, __ATOMIC_RELEASE);

    win->surface_hdr        = hdr;
    win->surface_pixels     = (const uint32_t *)((const uint8_t *)hdr + GFX_SHM_PIXELS_OFFSET);
    win->surface_last_frame = 0;
    win->surface_id         = id;

    if (hdr->magic != GFX_SHM_MAGIC) {
        printf("setting magic failed!\n");
        return 1;
    }

    return 0;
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
static void redraw(rect_t damage) {
    gfx_set_clip(damage);

    gfx_fill_rect(gfx_screen(), DESKTOP_COLOR);
    for (window_t *w = windows_tail; w; w = w->prev) draw_window(w);
    if (cursor.visible) draw_cursor();

    gfx_present(damage);
}

static window_t *create_win(const char *exec) {
    window_t *win = malloc(sizeof(window_t));
    if (!win) return NULL;

    *win = (window_t) {
        .frame = { 160, 120, SURFACE_W + 2, TITLE_H + SURFACE_H + 1 },
        .title = "Hello, plenjOS",
    };

    int surface_id = surface_create();
    if (surface_id < 0) {
        free(win);
        return NULL;
    }
    int res = surface_publish(surface_id, win);
    if (res) {
        surface_destroy(surface_id);
        free(win);
        return NULL;
    }

    win->next = windows_head;
    win->prev = NULL;
    if (windows_head) windows_head->prev = win;
    windows_head = win;
    if (!windows_tail) windows_tail = win;

    // Start terminal
    int master, slave;
    res;
    if ((res = syscall_create_pty(&master, &slave, O_NONBLOCK))) {
        syscall_shm_unmap(win->surface_hdr);
        surface_destroy(surface_id);
        free(win);
        fprintf(stderr, "syscall_create_pty() returned %d!\n", res);
        free(win);
        return NULL;
    }
    win->master = master;

    pid_t pid = fork();
    if (pid == 0) {
        close(master);
        dup2(slave, 0);
        dup2(slave, 1);
        dup2(slave, 2);
        if (slave > 2) close(slave);
        char sid[8];
        snprintf(sid, 8, "%d", win->surface_id);
        char *const argv[] = { exec, sid, NULL };
        execv(argv[0], argv);
        _exit(1);
    }
    close(slave);

    redraw(win->frame);
    return win;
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

    redraw(rect_union(old, win->frame));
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

    if (event.state == KEY_PRESSED || event.state == KEY_REPEAT) {
        char ctmp = _kbdev_get_ch(event.code, event.mods);
        if (ctmp == 0) {
            const char *str = NULL;
            switch (event.code) {
            case KEY_UP:
                str = "\x1b[A";
                break;
            case KEY_DOWN:
                str = "\x1b[B";
                break;
            case KEY_RIGHT:
                str = "\x1b[C";
                break;
            case KEY_LEFT:
                str = "\x1b[D";
                break;
            default:
                break;
            }
            if (str) write(win->master, str, strlen(str));
        } else {
            write(win->master, &ctmp, 1);
        }
    }

    return true;
}

// Mouse events are relative movements plus the state of all the buttons. This doesn't redraw; it adds to damage.
static void handle_mouse(mouse_event_t event, damage_t *damage) {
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

    window_t *w = windows_head;

    if (down && !was_down) {
        while (w) {
            if (point_in_rect(cursor.x, cursor.y, w->frame)) {
                if (w == windows_head) break;
                if (windows_tail == w) windows_tail = w->prev;
                if (w->next) w->next->prev = w->prev;
                if (w->prev) w->prev->next = w->next;
                windows_head->prev = w;
                w->next = windows_head;
                w->prev = NULL;
                windows_head = w;
                break;
            }
            w = w->next;
        }
        if (w) {
            rect_t title = { w->frame.x, w->frame.y, w->frame.w, TITLE_H };
            if (point_in_rect(cursor.x, cursor.y, title)) {
                dragging = true;
                grab_x   = cursor.x - w->frame.x;
                grab_y   = cursor.y - w->frame.y;
            }
        }
    } else if (!down) {
        dragging = false;
    }

    if (dragging) {
        rect_t old = windows_head->frame;

        set_window_pos(windows_head, cursor.x - grab_x, cursor.y - grab_y);

        damage_add(damage, old);
        damage_add(damage, windows_head->frame);
    }

    damage_add(damage, cursor_rect()); // where it is now
}

static void term_putc(char ch) {
    // Do nothing
}

int main(int argc, char **argv) {
    // Read every keyboard, as we don't know which one is in use
    static const char *const keyboard_paths[MAX_KEYBOARDS] = { "/dev/kbd0", "/dev/kbd1" };
    int keyboards[MAX_KEYBOARDS];
    int keyboard_count = 0;

    for (int i = 0; i < MAX_KEYBOARDS; i++) {
        int fd = open(keyboard_paths[i], O_RDONLY | O_NONBLOCK);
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
        int fd = open(mouse_paths[i], O_RDONLY | O_NONBLOCK);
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

    cursor.x       = gfx_screen().w / 2;
    cursor.y       = gfx_screen().h / 2;
    cursor.visible = mouse_count > 0;

    redraw(gfx_screen());

    window_t *shmgfx_win = create_win("/bin/shmgfx");
    window_t *term_win = create_win("/bin/term");

    bool running = true;
    while (running) {
        bool got_event = false;
        if (windows_head) {
            // Handle everything the mice have for us, then redraw just once
            damage_t damage = { 0 };
            for (int i = 0; i < mouse_count; i++) {
                while (read(mice[i], &mouse_event, sizeof(mouse_event)) == (ssize_t)sizeof(mouse_event)) {
                    got_event = true;
                    handle_mouse(mouse_event, &damage); // This will also switch windows if needed
                }
            }
            for (int i = 0; i < keyboard_count && running; i++) {
                // Reading a keyboard doesn't block; it returns 0 if there are no events
                if (read(keyboards[i], &event, sizeof(event)) == (ssize_t)sizeof(event)) {
                    got_event = true;
                    running   = handle_key(windows_head, event);
                }
            }
            if (damage.any) {
                redraw(damage.rect);
            }
        }
        damage_t damage = { 0 };
        for (window_t *win = windows_tail; win; win = win->prev) {
            char out[256];
            ssize_t n = read(win->master, out, sizeof(out));
            if (n > 0) {
                for (ssize_t i = 0; i < n; i++) term_putc(out[i]);
                got_event = true;
            }

            // A client finished a frame; show it
            if (win->surface_hdr) {
                uint32_t frame = __atomic_load_n(&win->surface_hdr->frame, __ATOMIC_ACQUIRE);
                if (frame != win->surface_last_frame) {
                    win->surface_last_frame = frame;
                    damage_add(&damage, window_client(win));
                }
            }
        }
        if (damage.any) redraw(damage.rect);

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
