a __LINE__
ab\
cd __LINE__ e\
f __LINE__
x /* multi
line
*/ y __LINE__
#define f(p,q) [p q __LINE__]
f(1,
 __LINE__
) z __LINE__
next
#define long_macro(a) \
    a a \
    a
long_macro(__LINE__)









far __LINE__
#line 100
__LINE__ __FILE__
#line 200 "virt.c"
__LINE__ __FILE__
#define LN 300 "mac\"ro.c"
#line LN
__LINE__ __FILE__
#include "inc/plain.h"
__LINE__ __FILE__
f(
__LINE__, __FILE__)
#define here __FILE__ : __LINE__
here
#
%: line 5
__LINE__
"str\
ing" __LI\
NE__ /\
/ comment \
still comment
tail ??/
joined
/\
* c *\
/ done __LINE__
# 77 "gnu.h"
__LINE__ __FILE__
#define alias f
alias(__LINE__,
__LINE__
) __LINE__
f(alias(__LINE__,
__LINE__),
__LINE__)
