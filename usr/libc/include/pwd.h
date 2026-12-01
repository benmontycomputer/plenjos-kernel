#ifndef _PWD_H
#define _PWD_H 1

#include "sys/types.h"

struct passwd {
    char *pw_name; // user name
    uid_t pw_uid;
    gid_t pw_gid;
    char *pw_dir;   // home directory
    char *pw_shell; // login shell
};

struct passwd *getpwuid(uid_t uid);

#endif /* _PWD_H */