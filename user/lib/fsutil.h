/* Recursive file operations shared by cp, mv and rm. */
#ifndef U_FSUTIL_H
#define U_FSUTIL_H

#define COPY_RECURSIVE 1
#define COPY_PRESERVE 2       /* mode and times */

/* Both return 0, or 1 after having reported the problem. */
int copy_tree(const char *from, const char *to, int flags);
int remove_tree(const char *path, int force);
/* Where `path` goes when it is copied or moved into directory `dir`, as a new string. */
char *path_into(const char *dir, const char *path);
/* The names in a directory, without "." and "..", sorted; -1 on error. */
struct vec;
int list_names(const char *dir, struct vec *out);

#endif
