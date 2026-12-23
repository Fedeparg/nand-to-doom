#ifndef _MATH_H
#define _MATH_H
#define HUGE_VAL 1e999
#define INFINITY 1e999f
#define NAN (0.0f / 0.0f)
double fabs(double x);
float fabsf(float x);
double floor(double x);
double ceil(double x);
double sqrt(double x);
double sin(double x);
double cos(double x);
double copysign(double x, double y);
float copysignf(float x, float y);
#endif
