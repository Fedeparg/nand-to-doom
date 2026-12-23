/* a name that must not be expanded again stays so after "##" with nothing */
#define CAT(a,b) a##b
#define XCAT(a,b) CAT(a,b)
#define AB AB/
#define F(x) <F(x)>
XCAT(AB,) XCAT(,AB) XCAT(A,B) XCAT(,F(1)) XCAT(F(1),)
