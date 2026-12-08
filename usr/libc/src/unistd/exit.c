#include "sys/syscall.h"
#include "unistd.h"

_Noreturn void _exit(int status) {
    // TODO: status, exit_group
    syscall_exit_group();
}