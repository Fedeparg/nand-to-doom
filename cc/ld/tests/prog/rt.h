#ifndef RT_H
#define RT_H
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
long sys_write(int fd, const void *p, unsigned long n);
void sys_exit(int code);
void print(const char *s);
void print_hex(uint32_t v);
void print_dec(int v);
void printk(const char *fmt, ...);
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int strcmp(const char *a, const char *b);
#endif
