/* Each line with an "error:" comment must be reported at that line, with that text,
 * and nothing else may be reported. */
struct inc;
struct s { int a; int a; };                     /* error: duplicate member */
struct t { int x; const int c; } st;
struct inc obj;                                 /* error: incomplete */
int redef;
char redef;                                     /* error: conflicting types */
int arr[-1];                                    /* error: negative */
void vv;                                        /* error: void */
enum e { A, A };                                /* error: redefinition */
static int f(int a, char *p) { return a + *p; }
int f2(void) { return undeclared; }             /* error: 'undeclared' is not declared */
int f3(void) { return f(1); }                   /* error: too few arguments */
int f4(void) { return f(1, 0, 3); }             /* error: too many arguments */
int f5(void) { st.nope = 1; return 0; }         /* error: nope */
int f6(void) { 1 = 2; return 0; }               /* error: cannot be assigned */
int f7(void) { st.c = 2; return 0; }            /* error: read-only */
int f8(int x) { return *x; }                    /* error: dereference */
int f9(void) { break; }                         /* error: break */
int f10(void) { goto nowhere; }                 /* error: nowhere */
int f11(int x) { case 1: return x; }            /* error: case */
int f12(int x) { switch (x) { case 1: case 1:; } return 0; }    /* error: duplicate case */
int f13(struct t a) { return a + 1; }           /* error: invalid operands */
int f14(int x) { return x(); }                  /* error: not a function */
int f15(void) { return sizeof(struct inc); }    /* error: incomplete */
int f16(void) { int a; char a; return 0; }      /* error: redefinition */
int f17(void) { return &1 != 0; }               /* error: address */
int f18(double d) { return d % 2; }             /* error: invalid operands */
_Static_assert(1 == 2, "maths");                /* error: maths */
_Complex double cx1;
_Complex double cx2 = cx1 * cx1;                /* error: not constant */
_Complex double cx3 = cx1 / 2.0i;               /* error: not constant */
_Complex double f19(void) { return cx1 % 2; }   /* error: invalid operands */
int f20(void) { return cx1 < cx1; }             /* error: invalid operands */
