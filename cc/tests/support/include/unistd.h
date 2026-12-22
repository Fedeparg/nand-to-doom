#ifndef _UNISTD_H
#define _UNISTD_H
#include <sys/types.h>
ssize_t read(int fd, void *p, size_t n);
ssize_t write(int fd, const void *p, size_t n);
int close(int fd);
void _exit(int code);
#endif
