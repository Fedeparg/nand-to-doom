#define N 4
#pragma pack(N) __LINE__ /* c */  "s"   'c'
#pragma
x
#pragma GCC poison_not
#define P(x) x
P(a _Pragma("foo bar") b)
_Pragma(L"wide one") z
#warning this is only a warning 'x
#if 0
#error not reached
#endif
