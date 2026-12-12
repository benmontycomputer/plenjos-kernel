#pragma once

// Normal exits return (code & 0xFF) << 8
// Signal exits return signal

#define WTERMSIG(s)    ((s) & 0x7f)
#define WIFEXITED(s)   (WTERMSIG(s) == 0)
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WIFSIGNALED(s) (((s) & 0x7f) != 0 && ((s) & 0x7f) != 0x7f)
#define WCOREDUMP(s)   ((s) & 0x80)

#define SIGSEGV 11 // Page fault, GPF fault
#define SIGFPE  8  // Divide error
#define SIGILL  4  // Invalid opcode
#define SIGBUS  7  // Alignment check, bus-like faults
#define SIGTRAP 5  // Breakpoint, debug