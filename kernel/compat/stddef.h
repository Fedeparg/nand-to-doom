/* Only until libc/include is in the tree. */
#ifndef COMPAT_STDDEF_H
#define COMPAT_STDDEF_H
typedef unsigned int size_t;
#ifndef NULL
#define NULL ((void *)0)
#endif
#define offsetof(t, m) ((size_t)&((t *)0)->m)
#endif
