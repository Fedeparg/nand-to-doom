#define V0(...) <__VA_ARGS__>
V0() V0(1) V0(1,2) V0(,) V0((1,2),3)
#define V1(a, ...) <a|__VA_ARGS__>
V1(1) V1(1,) V1(1,2,3) V1(,) V1()
#define C0(...) (0, ## __VA_ARGS__)
#define C1(a, ...) (a, ## __VA_ARGS__)
#define N 3
C0() C0(N) C0(N,N) C1(N) C1(N,) C1(N,N,N) C1(,)
#define named(fmt, args...) p(fmt, ##args) [args] #args
named(1) named(1,2,3)
#define two(a,b,...) b a __VA_ARGS__
two(1,2) two(1,2,3)
#define cnt(_1,_2,_3,n,...) n
#define count(...) cnt(__VA_ARGS__,3,2,1,0)
count(a) count(a,b) count(a,b,c)
#define first(a, ...) a
#define rest(a, ...) __VA_ARGS__
first(1,2,3) rest(1,2,3)
#define f() void
f() f ( ) f
#define one(x) <x>
one() one( ) one((,)) one([(,)])
#define ifdef_in_args(a,b) a b
ifdef_in_args(
#ifdef N
  1,
#else
  2,
#endif
  end)
