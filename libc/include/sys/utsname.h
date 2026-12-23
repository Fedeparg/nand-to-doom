#ifndef _SYS_UTSNAME_H
#define _SYS_UTSNAME_H
#include <n2d/abi.h>
struct utsname {            /* same layout as struct n2d_utsname */
    char sysname[32];
    char nodename[32];
    char release[32];
    char version[32];
    char machine[32];
};
int uname(struct utsname *u);
#endif
