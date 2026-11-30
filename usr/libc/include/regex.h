#ifndef _REGEX_H
#define _REGEX_H 1

#include "stddef.h"
#include "sys/types.h"

typedef ssize_t regoff_t;

typedef struct {
    size_t re_nsub; // number of parenthesized subexpressions
    void *re_data;
} regex_t;

typedef struct {
    regoff_t rm_so; // start of the match
    regoff_t rm_eo; // one past its end
} regmatch_t;

#define REG_EXTENDED 0x1
#define REG_ICASE    0x2
#define REG_NOSUB    0x4
#define REG_NEWLINE  0x8

#define REG_NOTBOL 0x1
#define REG_NOTEOL 0x2

#define REG_NOMATCH 1

int regcomp(regex_t *restrict preg, const char *restrict pattern, int cflags);
int regexec(const regex_t *restrict preg, const char *restrict string, size_t nmatch,
            regmatch_t pmatch[restrict], int eflags);
size_t regerror(int errcode, const regex_t *restrict preg, char *restrict errbuf, size_t errbuf_size);
void regfree(regex_t *preg);

#endif /* _REGEX_H */
