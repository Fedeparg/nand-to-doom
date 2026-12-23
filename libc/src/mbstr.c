/* "C" locale multibyte conversions: one byte per wide character. */
#include <stdlib.h>
#include <string.h>

int mbtowc(wchar_t *pwc, const char *s, size_t n)
{
    if (!s)
        return 0;
    if (!n)
        return -1;
    if (pwc)
        *pwc = (unsigned char)*s;
    return *s != 0;
}

int mblen(const char *s, size_t n)
{
    return mbtowc(NULL, s, n);
}

int wctomb(char *s, wchar_t wc)
{
    if (!s)
        return 0;
    if (wc < 0 || wc > 255)
        return -1;
    *s = (char)wc;
    return 1;
}

size_t mbstowcs(wchar_t *dst, const char *src, size_t n)
{
    size_t i;

    if (!dst)
        return strlen(src);
    for (i = 0; i < n; i++) {
        dst[i] = (unsigned char)src[i];
        if (!src[i])
            break;
    }
    return i;
}

size_t wcstombs(char *dst, const wchar_t *src, size_t n)
{
    size_t i;

    for (i = 0; !dst || i < n; i++) {
        if (src[i] < 0 || src[i] > 255)
            return (size_t)-1;
        if (dst)
            dst[i] = (char)src[i];
        if (!src[i])
            break;
    }
    return i;
}
