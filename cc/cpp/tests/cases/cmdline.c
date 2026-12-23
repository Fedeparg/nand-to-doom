// flags: -DA -DB=2 -DC= -DF(x,y)=x+y -D G=a=b -UB -DB=3 -U__n2d__ -U NEVER -include inc/pre.h -include inc/pre2.h
A B C F(1,2) G PRE PRE2 __n2d__ __FILE__ __LINE__
__STDC__ __STDC_VERSION__ __STDC_HOSTED__ __riscv __riscv_xlen __ILP32__ __CHAR_UNSIGNED__
__DATE__ __TIME__
#ifdef __ASSEMBLER__
asm
#endif
