/* recursion, blue paint and rescanning puzzles */
#define foo foo
foo
#define a b c
#define b a b
#define c b a
a b c
#define f(x) x f
f(1)(2)(3)
f(f)(f)
#define g(a) a*g
#define G(a) g(a)
g(2)(9)
G(2)(9)
#define i(a) a*h
#define h(a) i(a)
i(2)(9)
#define EMPTY
#define DEFER(x) x EMPTY
#define EXPAND(...) __VA_ARGS__
#define A() 123
DEFER(A)()
EXPAND(DEFER(A)())
#define OBSTRUCT(x) x DEFER(EMPTY)()
OBSTRUCT(A)()
EXPAND(OBSTRUCT(A)())
EXPAND(EXPAND(OBSTRUCT(A)()))
#define x(a) y(a) x
#define y(a) x(a) y
x(1)(2)(3)
#define lp (
#define id(x) x
#define call(m) m lp 1 )
call(id)
id(call(id))
#define two(a,b) b a
two(id, (5))
id(id)(id(id)(6))
#define obj fun
#define fun(v) obj v
obj(1)
fun(obj)(2)
#define nil(x)
nil(undefined nil(2))
#define m0(x) m1(x)
#define m1(x) m2(x) m0
#define m2(x) x
m0(m0)(m0)(3)
f
(9)
f /* c */
/* d */ (10) after
#define PRAGMA(x) _Pragma(#x)
PRAGMA(pack(push, 1)) int after_pragma;
_Pragma ( "GCC diagnostic ignored \"-Wfoo\"" )
#define GONE
#define gone()
+GONE+ -gone()- <GONE<= =gone()= /GONE/ a.GONE.b 1GONE.x LGONE"s"
