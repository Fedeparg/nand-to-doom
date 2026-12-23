/* Byte-wise string work: scanning, copying, comparing, number conversion. */
#include <stdio.h>
#include <string.h>

static const char text[] =
    "It was the best of times, it was the worst of times, it was the age of wisdom, it was the age "
    "of foolishness, it was the epoch of belief, it was the epoch of incredulity, it was the season "
    "of Light, it was the season of Darkness, it was the spring of hope, it was the winter of despair";

static char words[128][16];
static int counts[128], nwords;

static int length(const char *s)
{
    const char *p = s;

    while (*p)
        p++;
    return (int)(p - s);
}

static int compare(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static void copy(char *d, const char *s)
{
    while ((*d++ = *s++) != 0)
        ;
}

static int letter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static void add_word(const char *w)
{
    int i;

    for (i = 0; i < nwords; i++)
        if (compare(words[i], w) == 0) {
            counts[i]++;
            return;
        }
    copy(words[nwords], w);
    counts[nwords++] = 1;
}

static void split(const char *s)
{
    char w[16];
    int n = 0;

    for (;; s++) {
        if (letter(*s)) {
            if (n < 15)
                w[n++] = (char)(*s | 32);
        } else {
            if (n > 0) {
                w[n] = 0;
                add_word(w);
            }
            n = 0;
            if (!*s)
                break;
        }
    }
}

static char *decimal(char *p, int v)
{
    char t[12];
    int n = 0;
    unsigned u = v < 0 ? 0u - (unsigned)v : (unsigned)v;

    do {
        t[n++] = (char)('0' + u % 10);
        u /= 10;
    } while (u);
    if (v < 0)
        *p++ = '-';
    while (n > 0)
        *p++ = t[--n];
    *p = 0;
    return p;
}

int main(void)
{
    char line[600], *p;
    int i, k;
    unsigned sum = 0;
    unsigned h = 0;

    for (k = 0; k < 40; k++)
        split(text);
    for (i = 0; i < nwords; i++)
        sum = sum * 7 + (unsigned)(counts[i] * length(words[i]));
    printf("words %d %u\n", nwords, sum);
    for (k = 0; k < 60; k++) {
        p = line;
        for (i = 0; i < 40; i++) {
            p = decimal(p, i * 7919 * (k - 30));
            *p++ = ' ';
        }
        *p = 0;
        for (p = line; *p; p++)
            h = h * 33 + (unsigned char)*p;
        sum += (unsigned)length(line);
    }
    printf("numbers %u %u\n", h, sum);
    for (k = 0; k < 30; k++) {
        memcpy(line, text, sizeof text);
        for (p = line; (p = strchr(p, 'w')) != NULL; p++)
            *p = 'W';
        sum += (strcmp(line, text) < 0) + (unsigned)strlen(line);
    }
    printf("library %u\n", sum);
    return 0;
}
