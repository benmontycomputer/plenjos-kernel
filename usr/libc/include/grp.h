#ifndef _GRP_H
#define _GRP_H 1

#include "sys/types.h"

struct group {
    char *gr_name;
    gid_t gr_gid;
    char **gr_mem; // NULL-terminated list of member names
};

struct group *getgrgid(gid_t gid);

#endif /* _GRP_H */