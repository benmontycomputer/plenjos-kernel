#pragma once

#include "stdio.h"

// Ops for fd-backed streams. Hidden so they don't export from libc.so
extern __attribute__((visibility("hidden"))) const stream_ops_t __file_ops;
extern __attribute__((visibility("hidden"))) const stream_ops_t _fmem_ops;