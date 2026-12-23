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
#ident "something"
#define M 1
#pragma push_macro("M")
#undef M
#define M 2
M
_Pragma("push_macro(\"M\")")
#undef M
M
#pragma pop_macro("M")
M
#pragma pop_macro("M")
M
#pragma push_macro("UNDEFINED_ONE")
#define UNDEFINED_ONE 3
#pragma pop_macro("UNDEFINED_ONE")
UNDEFINED_ONE
