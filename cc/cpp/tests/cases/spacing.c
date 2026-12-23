/* white space around arguments and macros that vanish, made visible by # */
#define S(x) #x
#define X(x) S(x)
#define E
#define ID(x) x
#define G(a,b) a b
#define P(a,b) (b)
X([G(,)]) X([G(x,)]) X([G(,x)]) X([G(,)x]) X([ID()x]) X([ID( )x]) X([x ID()])
X([G(x,)y]) X(G(,E x)) X(P(,E x)) X(P(,ID() x)) X(P(,E)) X(P( , x ))
X(ID(ID(G(a,))b)) X(ID(ID(G(,a))b)) X(E E a E E b E)
X([ID( E)]) X([ID( ID())]) X([G(,ID() x)]) X([ID(ID() x)]) X((ID(ID(E E))))
#define C(...) __VA_ARGS__,##__VA_ARGS__
#define D(p) p	p
#define V(...) #__VA_ARGS__
#define XV(...) V(__VA_ARGS__)
XV(C( x)) XV(C(x)) X([D(ID())]) X([D( E)])
#define STAR *
X([ID(ID() STAR)]) X([G(,ID() STAR)])
#define SL(p) p /
X([SL(SL())]) X([SL(SL(E))])
