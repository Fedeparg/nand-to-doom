#include <stdlib.h>
#include <string.h>

#include "lcs.h"
#include "util.h"

/* Linear space divide and conquer on the edit graph: find a point on an optimal
 * path where forward and backward searches meet, then solve both halves. */
static void middle(const int *a, int n, const int *b, int m, int *vf, int *vb, int *mx, int *my)
{
    int delta = n - m, max = (n + m + 1) / 2, d, k;

    vf[1] = 0;
    vb[1] = 0;
    for (d = 0; d <= max; d++) {
        for (k = -d; k <= d; k += 2) {
            int x = (k == -d || (k != d && vf[k - 1] < vf[k + 1])) ? vf[k + 1] : vf[k - 1] + 1;
            int y = x - k;
            while (x < n && y < m && a[x] == b[y]) {
                x++;
                y++;
            }
            vf[k] = x;
            if ((delta & 1) && delta - k >= -(d - 1) && delta - k <= d - 1 && x + vb[delta - k] >= n) {
                *mx = x;
                *my = y;
                return;
            }
        }
        for (k = -d; k <= d; k += 2) {
            int x = (k == -d || (k != d && vb[k - 1] < vb[k + 1])) ? vb[k + 1] : vb[k - 1] + 1;
            int y = x - k;
            while (x < n && y < m && a[n - 1 - x] == b[m - 1 - y]) {
                x++;
                y++;
            }
            vb[k] = x;
            if (!(delta & 1) && delta - k >= -d && delta - k <= d && x + vf[delta - k] >= n) {
                *mx = n - x;
                *my = m - y;
                return;
            }
        }
    }
    *mx = n;
    *my = 0;
}

static void solve(const int *a, int n, const int *b, int m, char *adel, char *bins, int *vf, int *vb)
{
    int x, y;

    while (n && m && a[0] == b[0]) {
        a++, b++, adel++, bins++;
        n--, m--;
    }
    while (n && m && a[n - 1] == b[m - 1]) {
        n--;
        m--;
    }
    if (!n || !m) {
        memset(adel, 1, (size_t)n);
        memset(bins, 1, (size_t)m);
        return;
    }
    middle(a, n, b, m, vf, vb, &x, &y);
    if ((x == 0 && y == 0) || (x == n && y == m)) {
        memset(adel, 1, (size_t)n);
        memset(bins, 1, (size_t)m);
        return;
    }
    solve(a, x, b, y, adel, bins, vf, vb);
    solve(a + x, n - x, b + y, m - y, adel + x, bins + y, vf, vb);
}

void lcs_diff(const int *a, int na, const int *b, int nb, char *adel, char *bins)
{
    size_t size = (size_t)(2 * (na + nb) + 5);
    int *vf = xmalloc(size * sizeof *vf), *vb = xmalloc(size * sizeof *vb);

    memset(adel, 0, (size_t)na);
    memset(bins, 0, (size_t)nb);
    solve(a, na, b, nb, adel, bins, vf + na + nb + 2, vb + na + nb + 2);
    free(vf);
    free(vb);
}
