#define s(x) #x
#define xs(x) s(x)
#define N 10
s(N) xs(N)
s(  a    +	b  )
s("a\"b\\n" 'c' '\'' '"' L"w\t" \ @ $ `)
s(a/**/b) s(a//
) s()
s((a, b))
s(
line1
   line2 )
#define cm(...) s(__VA_ARGS__)
cm(1, 2,3 ,  4) cm() cm(,)
#define E
xs(E) xs(a E b) xs(E x E)
#define F(x) x
xs(F(1)+F( 2 ))
xs(__LINE__) xs(__FILE__)
#define q(a) a s(a)
q(N)
#define p(x) xs(x x)
p(-) p(N)
#define neg -
xs(neg neg 1) -neg-1 +N+
#define plus +
+plus+plus 1.plus. .5 5.E x.E+1
s(<: %: ??=)
xs(1.0e+5 0x1p-3 .. ...)
