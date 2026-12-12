#include "sys/syscall.h"
#include "unistd.h"

_Noreturn void _exit(int status) {
    syscall_exit_group(status);
}