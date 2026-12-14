#pragma once

#include "lib/ring_buffer.h"
#include "tty.h"
#include "vfs/vfs.h"

#include <stdint.h>

#define PTY_RB_SIZE 0x1000ULL

struct pty {
    struct tty tty;

    // Buffers of chars
    ring_buffer_t *to_slave;  // Goes to slave's stdin (e.g. keyboard)
    ring_buffer_t *to_master; // Comes from slave's stdout/stderr (e.g. program output)

    atomic_int open_ends;
};

struct pty *pty_create();

int pty_open_master(struct pty *pty, bool nonblock, vfs_handle_t **handle_out);
int pty_open_slave(struct pty *pty, bool nonblock, vfs_handle_t **handle_out);