/* Introsort: median-of-three quicksort, insertion sort for short runs and
 * heapsort when the recursion gets too deep. */
#include <stdlib.h>
#include <stdint.h>

typedef int (*cmp_fn)(const void *, const void *);

static void swap(char *a, char *b, size_t size)
{
    while (size--) {
        char t = *a;
        *a++ = *b;
        *b++ = t;
    }
}

static void insertion(char *base, size_t n, size_t size, cmp_fn cmp)
{
    size_t i, j;

    for (i = 1; i < n; i++)
        for (j = i; j && cmp(base + (j - 1) * size, base + j * size) > 0; j--)
            swap(base + (j - 1) * size, base + j * size, size);
}

static void sift(char *base, size_t root, size_t n, size_t size, cmp_fn cmp)
{
    for (;;) {
        size_t child = 2 * root + 1;
        if (child >= n)
            return;
        if (child + 1 < n && cmp(base + child * size, base + (child + 1) * size) < 0)
            child++;
        if (cmp(base + root * size, base + child * size) >= 0)
            return;
        swap(base + root * size, base + child * size, size);
        root = child;
    }
}

static void heapsort_range(char *base, size_t n, size_t size, cmp_fn cmp)
{
    size_t i;

    for (i = n / 2; i-- > 0;)
        sift(base, i, n, size, cmp);
    for (i = n; i-- > 1;) {
        swap(base, base + i * size, size);
        sift(base, 0, i, size, cmp);
    }
}

static void sort(char *base, size_t n, size_t size, cmp_fn cmp, int depth)
{
    while (n > 12) {
        char *mid = base + (n / 2) * size, *last = base + (n - 1) * size;
        size_t i = 0, j = n - 1;

        if (!depth--) {
            heapsort_range(base, n, size, cmp);
            return;
        }
        /* order first, middle, last; the median becomes the pivot at base */
        if (cmp(mid, base) < 0)
            swap(mid, base, size);
        if (cmp(last, mid) < 0) {
            swap(last, mid, size);
            if (cmp(mid, base) < 0)
                swap(mid, base, size);
        }
        swap(base, mid, size);
        /* Hoare partition; base[n-1] >= pivot stops the upward scan */
        for (;;) {
            do
                i++;
            while (i < n - 1 && cmp(base + i * size, base) < 0);
            while (j > 0 && cmp(base + j * size, base) > 0)
                j--;
            if (i >= j)
                break;
            swap(base + i * size, base + j * size, size);
            j--;
        }
        swap(base, base + j * size, size);
        /* recurse into the smaller side */
        if (j < n - j - 1) {
            sort(base, j, size, cmp, depth);
            base += (j + 1) * size;
            n -= j + 1;
        } else {
            sort(base + (j + 1) * size, n - j - 1, size, cmp, depth);
            n = j;
        }
    }
    insertion(base, n, size, cmp);
}

void qsort(void *base, size_t n, size_t size, cmp_fn cmp)
{
    size_t k;
    int depth = 0;

    if (!size)
        return;
    for (k = n; k; k >>= 1)
        depth += 2;
    sort(base, n, size, cmp, depth);
}

void *bsearch(const void *key, const void *base, size_t n, size_t size, cmp_fn cmp)
{
    const char *p = base;

    while (n) {
        const char *mid = p + (n / 2) * size;
        int r = cmp(key, mid);
        if (!r)
            return (void *)mid;
        if (r > 0) {
            p = mid + size;
            n -= n / 2 + 1;
        } else {
            n /= 2;
        }
    }
    return NULL;
}
