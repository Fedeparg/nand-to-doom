/* The toolchain image has no C library; env/v only needs these declarations. */
#ifndef N2D_TESTS_STRING_H
#define N2D_TESTS_STRING_H
#include <stddef.h>
void *memcpy(void *, const void *, size_t);
void *memset(void *, int, size_t);
size_t strlen(const char *);
int strcmp(const char *, const char *);
char *strcpy(char *, const char *);
#endif
