/* the operand of ", ##" is not expanded on its own first (it is rescanned) */
#define M m
#define A(...) , ## __VA_ARGS__
#define LOG(fmt, ...) printf(fmt, ## __VA_ARGS__)
#define N(a, r...) [a, ## r]
A(A()) A(A(1)) A(M) A(M, M)
LOG("x") LOG("%d", 1) LOG("%d", LOG("y", M))
N(1) N(1,) N(1, N(2)) N(1, N(2, M))
/* GCC: any comma just before "##" and the variable arguments counts */
#define H(r...) r##r
#define K(a, r...) a##r
#define C ,
#define Q(a, r...) C##r
H(,) K(,) K(,z) K((,),) Q(1) Q(1,2)
