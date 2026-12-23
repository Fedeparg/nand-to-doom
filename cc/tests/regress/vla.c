/* Variable-length arrays and variably modified types. */
#include <stdio.h>

static int sum(int n, int m, int a[n][m])
{
    int i, j, s = 0;
    for (i = 0; i < n; i++) for (j = 0; j < m; j++) s += a[i][j];
    return s + (int)(sizeof a[0]);
}
static int fill(int n)
{
    int a[n], b[n + 1][3], i, s = 0;
    for (i = 0; i < n; i++) { a[i] = i; b[i][2] = i * 2; }
    for (i = 0; i < n; i++) s += a[i] + b[i][2];
    return s + (int)sizeof a + (int)sizeof b;
}
int main(void)
{
    int n = 4, m = 3, i, j, total = 0;
    int g[n][m], (*p)[m] = g;
    for (i = 0; i < n; i++) for (j = 0; j < m; j++) g[i][j] = i * 10 + j;
    printf("%d %d %d\n", sum(n, m, g), p[2][1], (int)sizeof *p);
    printf("%d\n", fill(5));
    for (i = 1; i < 2000; i++) { char big[i * 10]; big[i] = 1; total += big[i]; if (i % 3 == 0) continue; big[0] = 2; }
    printf("%d\n", total);
    i = 0;
again: { char t[n * 1000]; t[5] = (char)i; if (i++ < 3000) goto again; }
    { typedef int row[n]; row r; n = 100; printf("%d %d\n", (int)(sizeof r / sizeof r[0]), i); }
    n = 3; printf("%d %d\n", (int)sizeof(int[n++]), n);
    return 0;
}
