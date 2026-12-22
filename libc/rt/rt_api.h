/* Public prototypes of the compiler runtime (docs/contracts/SOFTWARE.md s.2).
 * RT(name) lets the host tests reach the same functions under a prefix. */
#ifndef N2D_RT_API_H
#define N2D_RT_API_H

#ifndef RT
#define RT(name) name
#endif

/* 32-bit integer helpers */
unsigned int RT(__mulsi3)(unsigned int a, unsigned int b);
int RT(__divsi3)(int a, int b);
unsigned int RT(__udivsi3)(unsigned int a, unsigned int b);
int RT(__modsi3)(int a, int b);
unsigned int RT(__umodsi3)(unsigned int a, unsigned int b);

/* 64-bit integer helpers */
long long RT(__muldi3)(long long a, long long b);
long long RT(__divdi3)(long long a, long long b);
long long RT(__moddi3)(long long a, long long b);
long long RT(__divmoddi4)(long long a, long long b, long long *rem);
unsigned long long RT(__udivdi3)(unsigned long long a, unsigned long long b);
unsigned long long RT(__umoddi3)(unsigned long long a, unsigned long long b);
unsigned long long RT(__udivmoddi4)(unsigned long long a, unsigned long long b,
                                    unsigned long long *rem);
long long RT(__ashldi3)(long long a, int n);
long long RT(__ashrdi3)(long long a, int n);
long long RT(__lshrdi3)(long long a, int n);
int RT(__cmpdi2)(long long a, long long b);
int RT(__ucmpdi2)(unsigned long long a, unsigned long long b);
long long RT(__negdi2)(long long a);

/* bit operations */
int RT(__clzsi2)(unsigned int a);
int RT(__ctzsi2)(unsigned int a);
int RT(__clzdi2)(unsigned long long a);
int RT(__ctzdi2)(unsigned long long a);
int RT(__popcountsi2)(unsigned int a);
int RT(__popcountdi2)(unsigned long long a);
int RT(__paritysi2)(unsigned int a);
int RT(__ffssi2)(unsigned int a);
int RT(__ffsdi2)(unsigned long long a);
unsigned int RT(__bswapsi2)(unsigned int a);
unsigned long long RT(__bswapdi2)(unsigned long long a);

/* binary32 */
float RT(__addsf3)(float a, float b);
float RT(__subsf3)(float a, float b);
float RT(__mulsf3)(float a, float b);
float RT(__divsf3)(float a, float b);
float RT(__negsf2)(float a);
int RT(__eqsf2)(float a, float b);
int RT(__nesf2)(float a, float b);
int RT(__ltsf2)(float a, float b);
int RT(__lesf2)(float a, float b);
int RT(__gtsf2)(float a, float b);
int RT(__gesf2)(float a, float b);
int RT(__unordsf2)(float a, float b);

/* binary64 */
double RT(__adddf3)(double a, double b);
double RT(__subdf3)(double a, double b);
double RT(__muldf3)(double a, double b);
double RT(__divdf3)(double a, double b);
double RT(__negdf2)(double a);
int RT(__eqdf2)(double a, double b);
int RT(__nedf2)(double a, double b);
int RT(__ltdf2)(double a, double b);
int RT(__ledf2)(double a, double b);
int RT(__gtdf2)(double a, double b);
int RT(__gedf2)(double a, double b);
int RT(__unorddf2)(double a, double b);

/* conversions */
double RT(__extendsfdf2)(float a);
float RT(__truncdfsf2)(double a);
int RT(__fixsfsi)(float a);
int RT(__fixdfsi)(double a);
long long RT(__fixsfdi)(float a);
long long RT(__fixdfdi)(double a);
unsigned int RT(__fixunssfsi)(float a);
unsigned int RT(__fixunsdfsi)(double a);
unsigned long long RT(__fixunssfdi)(float a);
unsigned long long RT(__fixunsdfdi)(double a);
float RT(__floatsisf)(int a);
double RT(__floatsidf)(int a);
float RT(__floatdisf)(long long a);
double RT(__floatdidf)(long long a);
float RT(__floatunsisf)(unsigned int a);
double RT(__floatunsidf)(unsigned int a);
float RT(__floatundisf)(unsigned long long a);
double RT(__floatundidf)(unsigned long long a);

#endif
