extern int printf(const char *, ...);
struct p { int x, y; char c; };
static int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
int g[4] = {1, 2, 3};
double d = 1.5;
long long mul(long long a, int b) { return a * b + 7; }
int main(void)
{
    struct p q = {3, 4, 'x'};
    int i, s = 0;
    for (i = 0; i < 4; i++)
        s += g[i] * q.x;
    switch (s) { case 1: return 1; case 18: s = 2; break; default: return 9; }
    printf("fib %d %d %s %f %lld\n", fib(20), s, "hi", d * 2, mul(1LL << 33, 3));
    return 0;
}
