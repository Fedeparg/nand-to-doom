#define cat(a,b) a##b
#define xcat(a,b) cat(a,b)
#define N 4
cat(x, N) xcat(x, N) cat(N, N) xcat(N, N)
cat(1, e) cat(1e, +) cat(.,5) cat(+,+) cat(<<,=) cat(-, >) cat(L,'a') cat(L, "s")
cat(/, =) cat(#, #) cat(|, |) cat(:, >) cat(<, :) cat(%, :)
#define t3(a,b,c) a##b##c
t3(foo,,bar) t3(,,) t3(x,,) [t3(,,z)]
#define obj a##b
#define ab done
obj
#define pre(x) pre_##x
#define pre_q q_value
pre(q) pre(N) pre(a b) pre() pre(1 2)
#define suf(x) x##_s
suf(a b) suf(N)
#define hh a # ## # b
hh
#define mix(x) x ## #x
#define mix2(x) a ## # x
mix2(hi)
cat(cat, (1,2))
#define cc(a) cat(a, a)
cc(cc)
#define e(x) [x x##1 #x]
e(N)
#define G(x) x##x
#define xx yy
#define yy xx
G(x)
%:define DG(a) %:a a%:%:2
DG(k)
<: :> <% %> %:
??( ??) ??< ??> ??' ??! ??- "??=??/"
