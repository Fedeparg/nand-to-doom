/* Stands in for n2fs_glue.c in a tree without fs/. */
#include "vfs.h"

struct super *n2fs_probe(void);
struct super *n2fs_probe(void) { return NULL; }
