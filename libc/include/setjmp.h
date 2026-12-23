#ifndef _SETJMP_H
#define _SETJMP_H
/* ra, sp, s0..s11 */
typedef unsigned int jmp_buf[16];
int setjmp(jmp_buf env);
void longjmp(jmp_buf env, int val);
#endif
