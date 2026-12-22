# A comment with an apostrophe: don't
# define-less comment # and #x
#include "inc/regs.h"
#ifdef __ASSEMBLER__
    .text
#endif
    .globl  _start
_start:
    li      a0, 'a'
    li      a1, '\n'          # it's fine
    li a2,N
    la      sp, stack_top+STACK
    lw      t0, OFF(sp)
    addi    t0,t0,%lo(sym)
    lui     t1, %hi(sym)
1:  beqz    a0, 1b
    j       1f
#define SAVE(r, n) sw r, n*4(sp)
    SAVE(ra, 0)
    SAVE(s0,1) ; SAVE(s1,N)
#define LABEL(x) .L##x:
LABEL(loop)
    j .Lloop
#define CSR(x) csrr a0, x # read x
    CSR(mstatus)
#define d .
d d d d.L 1b a.b .5
#define STR(x) #x
    .asciz STR(hello  world)
    .asciz "#define not \" a directive"
/* C comment */ .word 1 // cpp comment
# unknown directive N is expanded
   # indented comment N
# 12
# if 0
hidden 'quote
# endif
#
.size _start, . - _start
.type _start, @function
.equ X, (1<<N)|3
foo ' bar /* not a comment */ N
baz " qux // N
#define TRAP(name) \
name:           \
    csrrw sp, mscratch, sp
TRAP(trap_entry)
.option pop
a$b \name ??= ??/
#define NOTHING(p)
#define ONE(p) p
-NOTHING(
) .word 1
+ONE(a
) .word 2
NOTHING(x) .word 3
    .word NOTHING(x),ONE(),4
#define GONE
+GONE+ -GONE- .GONE.GONE. #GONE# <GONE<
