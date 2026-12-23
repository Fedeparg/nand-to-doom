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
