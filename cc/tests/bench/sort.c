/* Sorting: quicksort, heapsort, merge sort of lists, a comparison callback. */
#include <stdio.h>
#include <string.h>

#define N 3000

struct rec {
    int key;
    short tag;
    unsigned char flags;
};

static int a[N], b[N];
static struct rec r[N];
static unsigned seed = 42;

static void fill(void)
{
    int i;

    for (i = 0; i < N; i++) {
        seed = seed * 1664525u + 1013904223u;
        a[i] = (int)(seed >> 8) - (1 << 23);
    }
}

static unsigned check(const int *v)
{
    unsigned h = 0;
    int i;

    for (i = 0; i < N; i++) {
        if (i && v[i - 1] > v[i])
            printf("not sorted at %d\n", i);
        h = h * 31 + (unsigned)v[i];
    }
    return h;
}

static void quick(int *v, int lo, int hi)
{
    while (lo < hi) {
        int p = v[(lo + hi) / 2], i = lo, j = hi;
        while (i <= j) {
            while (v[i] < p)
                i++;
            while (v[j] > p)
                j--;
            if (i <= j) {
                int t = v[i];
                v[i++] = v[j];
                v[j--] = t;
            }
        }
        if (j - lo < hi - i) {
            quick(v, lo, j);
            lo = i;
        } else {
            quick(v, i, hi);
            hi = j;
        }
    }
}

static void sift(int *v, int root, int n)
{
    int x = v[root], child;

    while ((child = 2 * root + 1) < n) {
        if (child + 1 < n && v[child] < v[child + 1])
            child++;
        if (x >= v[child])
            break;
        v[root] = v[child];
        root = child;
    }
    v[root] = x;
}

static void heap(int *v, int n)
{
    int i;

    for (i = n / 2 - 1; i >= 0; i--)
        sift(v, i, n);
    for (i = n - 1; i > 0; i--) {
        int t = v[0];
        v[0] = v[i];
        v[i] = t;
        sift(v, 0, i);
    }
}

static void merge(int *v, int *t, int n)
{
    int m = n / 2, i = 0, j = m, k = 0;

    if (n < 2)
        return;
    merge(v, t, m);
    merge(v + m, t, n - m);
    while (i < m && j < n)
        t[k++] = v[j] < v[i] ? v[j++] : v[i++];
    while (i < m)
        t[k++] = v[i++];
    memcpy(v, t, (size_t)k * sizeof *v);
}

static int by_key(const void *x, const void *y)
{
    const struct rec *p = x, *q = y;

    return p->key != q->key ? (p->key < q->key ? -1 : 1) : p->tag - q->tag;
}

static void shell(struct rec *v, int n, int (*cmp)(const void *, const void *))
{
    int gap, i, j;

    for (gap = n / 2; gap > 0; gap /= 2)
        for (i = gap; i < n; i++) {
            struct rec t = v[i];
            for (j = i; j >= gap && cmp(&v[j - gap], &t) > 0; j -= gap)
                v[j] = v[j - gap];
            v[j] = t;
        }
}

int main(void)
{
    unsigned h = 0;
    int i;

    fill();
    quick(a, 0, N - 1);
    printf("quick %u\n", check(a));
    fill();
    heap(a, N);
    printf("heap %u\n", check(a));
    fill();
    merge(a, b, N);
    printf("merge %u\n", check(a));
    fill();
    for (i = 0; i < N; i++) {
        r[i].key = a[i] >> 14;
        r[i].tag = (short)i;
        r[i].flags = (unsigned char)a[i];
    }
    shell(r, N, by_key);
    for (i = 0; i < N; i++)
        h = h * 31 + (unsigned)r[i].tag + r[i].flags;
    printf("shell %u\n", h);
    return 0;
}
