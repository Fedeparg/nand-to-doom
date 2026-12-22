/* What libm.a implements. Temporary stand-in for <math.h> (libc/include,
 * owned by the libc team): same names and FP_* values, to be reconciled at
 * merge. N2D_M(name) lets the host tests reach the functions under a prefix.
 * errno is never set. */
#ifndef N2D_MATH_H
#define N2D_MATH_H

#ifndef N2D_M
#define N2D_M(name) name
#endif

#ifndef HUGE_VAL
#define HUGE_VAL (1e300 * 1e300)
#define HUGE_VALF ((float)HUGE_VAL)
#define INFINITY HUGE_VALF
#define NAN (0.0F / 0.0F)
#endif
#ifndef FP_NAN
#define FP_NAN 0
#define FP_INFINITE 1
#define FP_ZERO 2
#define FP_SUBNORMAL 3
#define FP_NORMAL 4
#endif
#ifndef FP_ILOGB0
#define FP_ILOGB0 (-2147483647 - 1)
#define FP_ILOGBNAN 2147483647
#endif
#ifndef M_PI
#define M_E 2.7182818284590452354
#define M_LOG2E 1.4426950408889634074
#define M_LOG10E 0.43429448190325182765
#define M_LN2 0.69314718055994530942
#define M_LN10 2.30258509299404568402
#define M_PI 3.14159265358979323846
#define M_PI_2 1.57079632679489661923
#define M_PI_4 0.78539816339744830962
#define M_1_PI 0.31830988618379067154
#define M_2_PI 0.63661977236758134308
#define M_2_SQRTPI 1.12837916709551257390
#define M_SQRT2 1.41421356237309504880
#define M_SQRT1_2 0.70710678118654752440
#endif

/* behind the <math.h> classification macros */
int N2D_M(__fpclassify)(double x);
int N2D_M(__fpclassifyf)(float x);
int N2D_M(__signbit)(double x);
int N2D_M(__signbitf)(float x);
int N2D_M(__isnan)(double x);
int N2D_M(__isnanf)(float x);
int N2D_M(__isinf)(double x);
int N2D_M(__isinff)(float x);
int N2D_M(__isfinite)(double x);
int N2D_M(__isfinitef)(float x);

/* double */
double N2D_M(fabs)(double x);
double N2D_M(floor)(double x);
double N2D_M(ceil)(double x);
double N2D_M(trunc)(double x);
double N2D_M(round)(double x);
double N2D_M(rint)(double x);
double N2D_M(nearbyint)(double x);
long N2D_M(lround)(double x);
long N2D_M(lrint)(double x);
long long N2D_M(llround)(double x);
long long N2D_M(llrint)(double x);
double N2D_M(fmod)(double x, double y);
double N2D_M(remainder)(double x, double y);
double N2D_M(remquo)(double x, double y, int *q);
double N2D_M(modf)(double x, double *ip);
double N2D_M(frexp)(double x, int *e);
double N2D_M(ldexp)(double x, int n);
double N2D_M(scalbn)(double x, int n);
double N2D_M(scalbln)(double x, long n);
int N2D_M(ilogb)(double x);
double N2D_M(logb)(double x);
double N2D_M(copysign)(double x, double y);
double N2D_M(nextafter)(double x, double y);
double N2D_M(fmin)(double x, double y);
double N2D_M(fmax)(double x, double y);
double N2D_M(fdim)(double x, double y);
double N2D_M(nan)(const char *tag);
double N2D_M(sqrt)(double x);
double N2D_M(cbrt)(double x);
double N2D_M(hypot)(double x, double y);
double N2D_M(exp)(double x);
double N2D_M(exp2)(double x);
double N2D_M(expm1)(double x);
double N2D_M(log)(double x);
double N2D_M(log2)(double x);
double N2D_M(log10)(double x);
double N2D_M(log1p)(double x);
double N2D_M(pow)(double x, double y);
double N2D_M(sin)(double x);
double N2D_M(cos)(double x);
double N2D_M(tan)(double x);
double N2D_M(asin)(double x);
double N2D_M(acos)(double x);
double N2D_M(atan)(double x);
double N2D_M(atan2)(double y, double x);
double N2D_M(sinh)(double x);
double N2D_M(cosh)(double x);
double N2D_M(tanh)(double x);
double N2D_M(asinh)(double x);
double N2D_M(acosh)(double x);
double N2D_M(atanh)(double x);

/* float */
float N2D_M(fabsf)(float x);
float N2D_M(floorf)(float x);
float N2D_M(ceilf)(float x);
float N2D_M(truncf)(float x);
float N2D_M(roundf)(float x);
float N2D_M(rintf)(float x);
float N2D_M(nearbyintf)(float x);
long N2D_M(lroundf)(float x);
long N2D_M(lrintf)(float x);
long long N2D_M(llroundf)(float x);
long long N2D_M(llrintf)(float x);
float N2D_M(fmodf)(float x, float y);
float N2D_M(remainderf)(float x, float y);
float N2D_M(remquof)(float x, float y, int *q);
float N2D_M(modff)(float x, float *ip);
float N2D_M(frexpf)(float x, int *e);
float N2D_M(ldexpf)(float x, int n);
float N2D_M(scalbnf)(float x, int n);
float N2D_M(scalblnf)(float x, long n);
int N2D_M(ilogbf)(float x);
float N2D_M(logbf)(float x);
float N2D_M(copysignf)(float x, float y);
float N2D_M(nextafterf)(float x, float y);
float N2D_M(fminf)(float x, float y);
float N2D_M(fmaxf)(float x, float y);
float N2D_M(fdimf)(float x, float y);
float N2D_M(nanf)(const char *tag);
float N2D_M(sqrtf)(float x);
float N2D_M(cbrtf)(float x);
float N2D_M(hypotf)(float x, float y);
float N2D_M(expf)(float x);
float N2D_M(exp2f)(float x);
float N2D_M(expm1f)(float x);
float N2D_M(logf)(float x);
float N2D_M(log2f)(float x);
float N2D_M(log10f)(float x);
float N2D_M(log1pf)(float x);
float N2D_M(powf)(float x, float y);
float N2D_M(sinf)(float x);
float N2D_M(cosf)(float x);
float N2D_M(tanf)(float x);
float N2D_M(asinf)(float x);
float N2D_M(acosf)(float x);
float N2D_M(atanf)(float x);
float N2D_M(atan2f)(float y, float x);
float N2D_M(sinhf)(float x);
float N2D_M(coshf)(float x);
float N2D_M(tanhf)(float x);
float N2D_M(asinhf)(float x);
float N2D_M(acoshf)(float x);
float N2D_M(atanhf)(float x);

#endif
