#ifndef _SETJMP_H
#define _SETJMP_H
typedef int jmp_buf[16];
int setjmp(jmp_buf b);
void longjmp(jmp_buf b, int v);
#endif
