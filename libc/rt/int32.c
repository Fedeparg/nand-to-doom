/* 32-bit multiply/divide helpers, present for completeness.
 * Relies on the compiler to inline: 32-bit multiply, divide and remainder
 * (RV32M instructions). */
#include "rt.h"

u32 __mulsi3(u32 a, u32 b) { return a * b; }
int __divsi3(int a, int b) { return a / b; }
u32 __udivsi3(u32 a, u32 b) { return a / b; }
int __modsi3(int a, int b) { return a % b; }
u32 __umodsi3(u32 a, u32 b) { return a % b; }
