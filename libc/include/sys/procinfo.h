/* The process list, one entry per call: -1 with ESRCH past the end. */
#ifndef _SYS_PROCINFO_H
#define _SYS_PROCINFO_H
#include <n2d/abi.h>
int procinfo(int index, struct n2d_procinfo *info);
#endif
