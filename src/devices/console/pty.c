#include "pty.h"

#include "arch/x86_64/common.h"
#include "lib/kmalloc.h"
#include "lib/special_mem/fixed_size_allocator.h"
#include "lib/stdio.h"
#include "vfs/fscache.h"

static fixed_size_allocator_t _pty_fsa = FSA_DEFAULT(sizeof(struct pty));

// Note: for blocking handles, writes should wait for full write, while reads may return after the first byte
// For non-blocking, return -EAGAIN

static ssize_t pty_master_read(vfs_handle_t *handle, void *buf, size_t len);
static ssize_t pty_master_write(vfs_handle_t *handle, const void *buf, size_t len);

static ssize_t pty_slave_read(vfs_handle_t *handle, void *buf, size_t len);
static ssize_t pty_slave_write(vfs_handle_t *handle, const void *buf, size_t len);
static int pty_master_or_slave_close(vfs_handle_t *handle);

static const vfs_ops_block_t pty_master_ops = {
    .fsname = "ptymaster",
    .read   = pty_master_read,
    .write  = pty_master_write,
    .close  = pty_master_or_slave_close,
};

static const vfs_ops_block_t pty_slave_ops = {
    .fsname = "ptyslave",
    .read   = pty_slave_read,
    .write  = pty_slave_write,
    .close  = pty_master_or_slave_close,
};

static fscache_node_t pty_master_node = FSCACHE_STATIC_NODE(&pty_master_ops);
static fscache_node_t pty_slave_node  = FSCACHE_STATIC_NODE(&pty_slave_ops);

struct pty *pty_create() {
    struct pty *pty = fsa_alloc(&_pty_fsa);
    if (!pty) {
        kout(KERNEL_WARN, "OOM: pty_create(): fsa_alloc() failed!\n");
        return NULL;
    }

    pty->to_master = kmalloc_heap(RING_BUFFER_KMALLOC_SIZE(PTY_RB_SIZE, 1));
    pty->to_slave  = kmalloc_heap(RING_BUFFER_KMALLOC_SIZE(PTY_RB_SIZE, 1));

    if (!pty->to_master || !pty->to_slave) {
        kout(KERNEL_WARN, "OOM: pty_create(): kmalloc_heap() failed!\n");
        if (pty->to_master) kfree_heap(pty->to_master);
        if (pty->to_slave) kfree_heap(pty->to_slave);
        return NULL;
    }

    *pty->to_master = (ring_buffer_t)RING_BUFFER_INIT(PTY_RB_SIZE, 1);
    *pty->to_slave  = (ring_buffer_t)RING_BUFFER_INIT(PTY_RB_SIZE, 1);

    return pty;
}

int pty_open_master(struct pty *pty, bool nonblock, vfs_handle_t **handle_out) {
    _fscache_wait_for_node_readable(&pty_master_node);
    int res = vfs_helper_create_handle(&pty_master_node, ACCESS_READ | ACCESS_WRITE, nonblock ? VFS_NONBLOCK : 0,
                                       handle_out);
    _fscache_release_node_readable(&pty_master_node);
    if (!res) atomic_fetch_add(&pty->open_ends, 1);
    (*handle_out)->instance_data[0] = (uint64_t)pty;
    return res;
}

int pty_open_slave(struct pty *pty, bool nonblock, vfs_handle_t **handle_out) {
    _fscache_wait_for_node_readable(&pty_slave_node);
    int res = vfs_helper_create_handle(&pty_slave_node, ACCESS_READ | ACCESS_WRITE, nonblock ? VFS_NONBLOCK : 0,
                                       handle_out);
    _fscache_release_node_readable(&pty_slave_node);
    if (!res) atomic_fetch_add(&pty->open_ends, 1);
    (*handle_out)->instance_data[0] = (uint64_t)pty;
    return res;
}

static ssize_t pty_read(vfs_handle_t *handle, void *buf, size_t len, ring_buffer_t *rb) {
    char *cbuf  = buf;
    ssize_t res = 0;
    if (!(handle->flags & VFS_NONBLOCK)) {
        // On blocking handles, ensure at least one byte is read to avoid returning 0 (EOF)
        if (ring_buffer_pop_wait(rb, cbuf + res)) return -EIO;
        res++;
    }
    while (res < (ssize_t)len) {
        if (ring_buffer_pop(rb, cbuf + res)) break;
        res++;
    }
    return res ? res : -EAGAIN;
}

static inline ssize_t pty_write(vfs_handle_t *handle, const void *buf, size_t len, ring_buffer_t *rb) {
    const char *cbuf = buf;
    if (handle->flags & VFS_NONBLOCK) {
        ssize_t res = 0;
        while (res < (ssize_t)len) {
            if (ring_buffer_push(rb, cbuf + res, true)) break;
            res++;
        }
        return res ? res : -EAGAIN;
    } else {
        ssize_t res = 0;
        while (res < (ssize_t)len) {
            if (ring_buffer_push_wait(rb, cbuf + res)) break;
            res++;
        }
        return res ? res : -EINTR;
    }
}

// TODO: if one end closes, return EOF
static ssize_t pty_master_read(vfs_handle_t *handle, void *buf, size_t len) {
    struct pty *pty = (struct pty *)handle->instance_data[0];

    return pty_read(handle, buf, len, pty->to_master);
}
static ssize_t pty_master_write(vfs_handle_t *handle, const void *buf, size_t len) {
    struct pty *pty = (struct pty *)handle->instance_data[0];

    return pty_write(handle, buf, len, pty->to_slave);
}

static ssize_t pty_slave_read(vfs_handle_t *handle, void *buf, size_t len) {
    struct pty *pty = (struct pty *)handle->instance_data[0];

    return pty_read(handle, buf, len, pty->to_slave);
}
static ssize_t pty_slave_write(vfs_handle_t *handle, const void *buf, size_t len) {
    struct pty *pty = (struct pty *)handle->instance_data[0];

    return pty_write(handle, buf, len, pty->to_master);
}
static int pty_master_or_slave_close(vfs_handle_t *handle) {
    struct pty *pty = (struct pty *)handle->instance_data[0];
    int old = atomic_fetch_sub(&pty->open_ends, 1);
    if (old == 1) {
        kfree_heap(pty->to_master);
        kfree_heap(pty->to_slave);
        fsa_free(&_pty_fsa, pty);
    }
    return 0;
}