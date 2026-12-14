#include "libplenja-gui.h"
#include "plenjos/gfx_shm.h"
#include "plenjos/syscall.h"
#include "stdio.h"
#include "sys/syscall.h"
#include "unistd.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define FRAMES         300
#define FRAME_MS       16
#define HEADER_WAIT_MS 5000

static gui_surface_t surface;
static int x = 0;
static int y = 0;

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

    int res = gui_open(&surface, shm_id);
    if (res) {
        printf("term: gui_open(%d) failed (res %d)\n", shm_id, res);
        return 1;
    }

    int master, slave;
    res = syscall_create_pty(&master, &slave, SYSCALL_OPEN_FLAG_NONBLOCK);
    if (res) {
        printf("term: syscall_create_pty() failed (res %d)\n", res);
        return 1;
    }

    pid_t pid = fork();
    if (pid == 0) {
        close(master);
        dup2(slave, 0);
        dup2(slave, 1);
        dup2(slave, 2);
        if (slave > 2) close(slave);
        char *const argv[] = { "/bin/init", NULL };
        execv(argv[0], argv);
        _exit(1);
    }
    close(slave);

    int cols = (surface.width / GUI_FONT_W);
    int rows = (surface.height / GUI_FONT_H);
    char *buf = malloc(rows * cols);
    if (!buf) {
        return 1;
    }
    memset(buf, ' ', rows * cols);

    while (true) {
        gfx_event_t ev;
        bool event_handled = gui_poll_event(&surface, &ev);
        if (event_handled) {
            if (ev.type == GFX_EV_KEY) {
                if (ev.key.state == KEY_PRESSED || ev.key.state == KEY_REPEAT) {
                    char ctmp = _kbdev_get_ch(ev.key.code, ev.key.mods);
                    if (ctmp == 0) {
                        const char *str = NULL;
                        switch (ev.key.code) {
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
                        if (str) {
                            write(master, str, strlen(str));
                        }
                    } else {
                        write(master, &ctmp, 1);
                    }
                }
            }
        }

        char ch;
        while (read(master, &ch, 1) == 1) {
            while (x >= cols) {
                x -= cols;
                y++;
            }
            size_t index = x + y * cols;
            if (index >= rows * cols) {
                size_t scroll = 1 + (index - (rows * cols)) / cols;
                y -= scroll;
                memcpy(buf, buf + scroll * cols, (rows - scroll) * cols);
                index = x + y * cols;
                gui_fill_rect(&surface, 0, 0, surface.width, surface.height, 0x000000);
                memset(buf + index, ' ', rows * cols - index);
            }
            if (ch == '\n') {
                memset(buf + index, ' ', cols - x - 1);
                buf[index + cols - x - 1] = '\n';
                x = 0;
                y++;
            } else {
                buf[index] = ch;
                x++;
            }
        }

        gui_draw_text(&surface, 0, 0, buf, 0xFFFFFF, true);
        gui_present(&surface);

        if (!event_handled) syscall_sleep(5);
    }

    gui_close(&surface);
    printf("shmgfx: done\n");
    return 0;
}
