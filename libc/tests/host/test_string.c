#include <ctype.h>
#include <strings.h>
#include "t.h"

void *n2d_memcpy(void *, const void *, size_t);
void *n2d_memmove(void *, const void *, size_t);
void *n2d_memset(void *, int, size_t);
int n2d_memcmp(const void *, const void *, size_t);
void *n2d_memchr(const void *, int, size_t);
size_t n2d_strlen(const char *);
size_t n2d_strnlen(const char *, size_t);
char *n2d_strcpy(char *, const char *);
char *n2d_strncpy(char *, const char *, size_t);
char *n2d_strcat(char *, const char *);
char *n2d_strncat(char *, const char *, size_t);
char *n2d_stpcpy(char *, const char *);
int n2d_strcmp(const char *, const char *);
int n2d_strncmp(const char *, const char *, size_t);
int n2d_strcasecmp(const char *, const char *);
int n2d_strncasecmp(const char *, const char *, size_t);
char *n2d_strchr(const char *, int);
char *n2d_strrchr(const char *, int);
size_t n2d_strspn(const char *, const char *);
size_t n2d_strcspn(const char *, const char *);
char *n2d_strpbrk(const char *, const char *);
char *n2d_strstr(const char *, const char *);
char *n2d_strtok(char *, const char *);
char *n2d_strtok_r(char *, const char *, char **);
size_t n2d_strxfrm(char *, const char *, size_t);
int n2d_strcoll(const char *, const char *);
char *n2d_strdup(const char *);
char *n2d_strndup(const char *, size_t);
void n2d_free(void *);
char *n2d_strerror(int);
int n2d_isalnum(int), n2d_isalpha(int), n2d_isblank(int), n2d_iscntrl(int),
    n2d_isdigit(int), n2d_isgraph(int), n2d_islower(int), n2d_isprint(int),
    n2d_ispunct(int), n2d_isspace(int), n2d_isupper(int), n2d_isxdigit(int),
    n2d_tolower(int), n2d_toupper(int);

static int sign(int v) { return (v > 0) - (v < 0); }

/* short strings over a small alphabet, so that matches happen */
static void rstr(char *s, int max)
{
    static const char alpha[] = "aAbBc ,.\t\x80\xff";
    int n = (int)rn((unsigned)max), i;
    for (i = 0; i < n; i++)
        s[i] = alpha[rn(rn(4) ? 4 : sizeof alpha - 1)];
    s[n] = 0;
}

int main(int argc, char **argv)
{
    long it;
    int c;
    T_INIT();

    for (c = -1; c < 256; c++) {
#define CT(f) CHECK(!!n2d_##f(c) == !!f(c), #f "(%d)", c)
        CT(isalnum); CT(isalpha); CT(isblank); CT(iscntrl); CT(isdigit); CT(isgraph);
        CT(islower); CT(isprint); CT(ispunct); CT(isspace); CT(isupper); CT(isxdigit);
        CHECK(n2d_tolower(c) == tolower(c), "tolower(%d)", c);
        CHECK(n2d_toupper(c) == toupper(c), "toupper(%d)", c);
    }
    for (c = 0; c < 135; c++)
        if (c != 15 && c != 26 && c != 35 && c != 37 && c < 41) /* numbers abi.h defines */
            CHECK(!strcmp(n2d_strerror(c), strerror(c)), "strerror(%d): %s / %s", c,
                  n2d_strerror(c), strerror(c));

    for (it = 0; it < 4000 * t_scale; it++) {
        /* memory functions at all alignments, with overlap */
        unsigned char a[256], b[256];
        unsigned i, d = rn(64), s = rn(64), n = rn(180);
        int v = (int)rn(512) - 128;
        for (i = 0; i < sizeof a; i++)
            a[i] = b[i] = (unsigned char)rnd();
        CHECK(n2d_memmove(a + d, a + s, n) == a + d, "memmove ret");
        memmove(b + d, b + s, n);
        CHECK(!memcmp(a, b, sizeof a), "memmove %u %u %u", d, s, n);
        CHECK(n2d_memset(a + d, v, n) == a + d, "memset ret");
        memset(b + d, v, n);
        CHECK(!memcmp(a, b, sizeof a), "memset %u %u", d, n);
        if (s + n <= d + 0u || d + n <= s) {
            n2d_memcpy(a + d, a + s, n);
            memcpy(b + d, b + s, n);
            CHECK(!memcmp(a, b, sizeof a), "memcpy %u %u %u", d, s, n);
        }
        memcpy(b, a, sizeof a);
        if (n && rn(2))
            b[d + rn(n)] ^= (unsigned char)(1 + rn(255));
        CHECK(sign(n2d_memcmp(a + d, b + d, n)) == sign(memcmp(a + d, b + d, n)), "memcmp");
        CHECK(n2d_memchr(a + d, a[s], n) == memchr(a + d, a[s], n), "memchr");
    }

    for (it = 0; it < 10000 * t_scale; it++) {
        char x[64], y[64], z[16], o1[200], o2[200];
        size_t n = rn(24);
        int ch = rn(5) ? "aAbc "[rn(5)] : 0;
        rstr(x, 40);
        rstr(y, rn(2) ? 4 : 40);
        rstr(z, 6);
        CHECK(n2d_strlen(x) == strlen(x), "strlen");
        CHECK(n2d_strnlen(x, n) == strnlen(x, n), "strnlen");
        CHECK(sign(n2d_strcmp(x, y)) == sign(strcmp(x, y)), "strcmp %s %s", x, y);
        CHECK(sign(n2d_strcoll(x, y)) == sign(strcmp(x, y)), "strcoll");
        CHECK(sign(n2d_strncmp(x, y, n)) == sign(strncmp(x, y, n)), "strncmp");
        CHECK(sign(n2d_strcasecmp(x, y)) == sign(strcasecmp(x, y)), "strcasecmp %s %s", x, y);
        CHECK(sign(n2d_strncasecmp(x, y, n)) == sign(strncasecmp(x, y, n)), "strncasecmp");
        CHECK(n2d_strchr(x, ch) == strchr(x, ch), "strchr");
        CHECK(n2d_strrchr(x, ch) == strrchr(x, ch), "strrchr");
        CHECK(n2d_strspn(x, z) == strspn(x, z), "strspn");
        CHECK(n2d_strcspn(x, z) == strcspn(x, z), "strcspn");
        CHECK(n2d_strpbrk(x, z) == strpbrk(x, z), "strpbrk");
        CHECK(n2d_strstr(x, z) == strstr(x, z), "strstr %s %s", x, z);

        memset(o1, 7, sizeof o1); memset(o2, 7, sizeof o2);
        n2d_strcpy(o1, x); strcpy(o2, x);
        n2d_strcat(o1, y); strcat(o2, y);
        n2d_strncat(o1, z, n); strncat(o2, z, n);
        CHECK(!memcmp(o1, o2, sizeof o1), "strcpy/cat/ncat");
        n2d_strncpy(o1, x, n); strncpy(o2, x, n);
        CHECK(!memcmp(o1, o2, sizeof o1), "strncpy");
        CHECK(n2d_stpcpy(o1, y) - o1 == stpcpy(o2, y) - o2, "stpcpy");
        CHECK(n2d_strxfrm(o1, x, n) == strlen(x), "strxfrm");

        {
            char t1[64], t2[64], *s1, *s2, *p1, *p2;
            strcpy(t1, x); strcpy(t2, x);
            p1 = n2d_strtok_r(t1, z, &s1);
            p2 = strtok_r(t2, z, &s2);
            for (;;) {
                CHECK((!p1 && !p2) || (p1 && p2 && p1 - t1 == p2 - t2 && !strcmp(p1, p2)), "strtok_r");
                if (!p1 || !p2)
                    break;
                p1 = n2d_strtok_r(NULL, z, &s1);
                p2 = strtok_r(NULL, z, &s2);
            }
            strcpy(t1, x); strcpy(t2, x);
            p1 = n2d_strtok(t1, " ,");
            p2 = strtok(t2, " ,");
            while (p1 && p2) {
                CHECK(!strcmp(p1, p2), "strtok");
                p1 = n2d_strtok(NULL, " ,");
                p2 = strtok(NULL, " ,");
            }
            CHECK(!p1 && !p2, "strtok end");
        }
        {
            char *d1 = n2d_strdup(x), *d2 = n2d_strndup(x, n);
            CHECK(d1 && !strcmp(d1, x), "strdup");
            CHECK(d2 && strlen(d2) == strnlen(x, n) && !strncmp(d2, x, n), "strndup");
            n2d_free(d1);
            n2d_free(d2);
        }
    }
    return t_done("string");
}
