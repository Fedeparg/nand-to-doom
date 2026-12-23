/* tr [-cds] set1 [set2] */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "escape.h"
#include "util.h"

static int next_char(const char **p)
{
    int c = (unsigned char)*(*p)++;
    if (c == '\\' && **p) {
        const char *q = *p;
        int e = parse_escape(&q, 0);
        if (e >= 0) {
            *p = q;
            return e;
        }
        return (unsigned char)*(*p)++;
    }
    return c;
}

/* The characters of a set in order; pad_from is where [c*] wants filling. */
static void expand_set(const char *s, struct buf *out, size_t want)
{
    static const struct { const char *name; int (*fn)(int); } classes[] = {
        { "alnum", isalnum }, { "alpha", isalpha }, { "cntrl", iscntrl }, { "digit", isdigit },
        { "graph", isgraph }, { "lower", islower }, { "print", isprint }, { "punct", ispunct },
        { "space", isspace }, { "upper", isupper }, { "xdigit", isxdigit },
    };

    while (*s) {
        int c, i;
        if (s[0] == '[' && s[1] == ':') {
            const char *end = strstr(s + 2, ":]");
            if (end) {
                size_t n = (size_t)(end - s - 2);
                int blank = n == 5 && !memcmp(s + 2, "blank", 5);
                size_t k;
                for (k = 0; k < sizeof classes / sizeof *classes; k++)
                    if (strlen(classes[k].name) == n && !memcmp(s + 2, classes[k].name, n))
                        break;
                if (!blank && k == sizeof classes / sizeof *classes)
                    die(1, "unknown class");
                for (i = 0; i < 128; i++)
                    if (blank ? i == ' ' || i == '\t' : classes[k].fn(i) != 0)
                        buf_addc(out, i);
                s = end + 2;
                continue;
            }
        }
        if (s[0] == '[' && s[1] == '=' && s[2] && s[3] == '=' && s[4] == ']') {
            buf_addc(out, s[2]);
            s += 5;
            continue;
        }
        if (s[0] == '[' && s[1]) {      /* [c*n] */
            const char *p = s + 1;
            c = next_char(&p);
            if (*p == '*') {
                long n = 0;
                const char *q = p + 1;
                while (isdigit((unsigned char)*q))
                    n = n * 10 + *q++ - '0';
                if (*q == ']') {
                    if (!n)
                        n = want > out->n + strlen(q + 1) ? (long)(want - out->n - strlen(q + 1)) : 0;
                    while (n--)
                        buf_addc(out, c);
                    s = q + 1;
                    continue;
                }
            }
        }
        c = next_char(&s);
        if (*s == '-' && s[1]) {
            int hi;
            s++;
            hi = next_char(&s);
            if (hi < c)
                die(1, "reversed range");
            for (i = c; i <= hi; i++)
                buf_addc(out, i);
        } else {
            buf_addc(out, c);
        }
    }
}

int main(int argc, char **argv)
{
    int i = 1, complement = 0, del = 0, squeeze = 0, c, last = -1;
    struct buf s1 = { NULL, 0, 0 }, s2 = { NULL, 0, 0 };
    unsigned char in1[256], in2[256], map[256];
    size_t k, j;

    progname = "tr";
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *o;
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (o = argv[i] + 1; *o; o++) {
            if (*o == 'c' || *o == 'C')
                complement = 1;
            else if (*o == 'd')
                del = 1;
            else if (*o == 's')
                squeeze = 1;
            else
                usage("[-cds] set1 [set2]");
        }
    }
    if (i >= argc || argc - i > 2 || (argc - i < 2 && !del && !squeeze))
        usage("[-cds] set1 [set2]");
    expand_set(argv[i], &s1, 0);
    memset(in1, 0, sizeof in1);
    memset(in2, 0, sizeof in2);
    for (k = 0; k < s1.n; k++)
        in1[(unsigned char)s1.p[k]] = 1;
    if (complement) {
        s1.n = 0;
        for (c = 0; c < 256; c++)
            if (!in1[c])
                buf_addc(&s1, c);
        for (c = 0; c < 256; c++)
            in1[c] = (unsigned char)!in1[c];
    }
    if (i + 1 < argc) {
        expand_set(argv[i + 1], &s2, s1.n);
        for (k = 0; k < s2.n; k++)
            in2[(unsigned char)s2.p[k]] = 1;
    }
    for (c = 0; c < 256; c++)
        map[c] = (unsigned char)c;
    if (!del && s2.n)
        for (k = 0; k < s1.n; k++) {
            j = k < s2.n ? k : s2.n - 1;
            map[(unsigned char)s1.p[k]] = (unsigned char)s2.p[j];
        }
    while ((c = getchar()) != EOF) {
        if (del) {
            if (in1[c])
                continue;
        } else {
            c = map[c];
        }
        if (squeeze && c == last && ((del || argc - i == 2) ? in2[c] : in1[c]))
            continue;
        putchar(c);
        last = c;
    }
    return finish_output(0);
}
