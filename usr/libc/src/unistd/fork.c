#include "errno.h"
#include "sys/syscall.h"
#include "unistd.h"

pid_t fork(void) {
    pid_t res = syscall_fork();
    if (res < 0) {
        errno = -(int)res;
        return -1;
    }

    return res;
}