/* Permission bits written as chmod writes them. */
#ifndef U_MODE_H
#define U_MODE_H

/* Applies spec (octal, or clauses such as "u+x,go=r") to *mode. umask_bits
 * limits clauses that name nobody. 0, or -1 if spec is not a mode. */
int mode_apply(const char *spec, unsigned *mode, int is_dir, unsigned umask_bits);

#endif
