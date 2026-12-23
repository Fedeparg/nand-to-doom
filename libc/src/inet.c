/* Byte order (the target is little-endian) and dotted-quad addresses. */
#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

uint16_t htons(uint16_t v)
{
    return (uint16_t)((v >> 8) | (v << 8));
}

uint32_t htonl(uint32_t v)
{
    return (v >> 24) | ((v >> 8) & 0xff00) | ((v << 8) & 0xff0000) | (v << 24);
}

uint16_t ntohs(uint16_t v) { return htons(v); }
uint32_t ntohl(uint32_t v) { return htonl(v); }

/* Strict "a.b.c.d", no leading zeros. */
static int parse(const char *s, unsigned char out[4])
{
    int i;

    for (i = 0; i < 4; i++) {
        unsigned int v = 0, n = 0;
        while (*s >= '0' && *s <= '9') {
            if (n && !v)
                return 0;
            v = v * 10 + (unsigned)(*s++ - '0');
            n++;
            if (v > 255)
                return 0;
        }
        if (!n || (i < 3 && *s++ != '.'))
            return 0;
        out[i] = (unsigned char)v;
    }
    return !*s;
}

int inet_pton(int af, const char *src, void *dst)
{
    unsigned char b[4];

    if (af != AF_INET) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    if (!parse(src, b))
        return 0;
    memcpy(dst, b, 4);
    return 1;
}

int inet_aton(const char *s, struct in_addr *out)
{
    return inet_pton(AF_INET, s, out) == 1;
}

in_addr_t inet_addr(const char *s)
{
    struct in_addr a;
    return inet_aton(s, &a) ? a.s_addr : INADDR_NONE;
}

const char *inet_ntop(int af, const void *src, char *dst, socklen_t size)
{
    const unsigned char *b = src;
    char tmp[INET_ADDRSTRLEN];

    if (af != AF_INET) {
        errno = EAFNOSUPPORT;
        return NULL;
    }
    snprintf(tmp, sizeof tmp, "%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
    if (strlen(tmp) >= size) {
        errno = ENOSPC;
        return NULL;
    }
    return strcpy(dst, tmp);
}

char *inet_ntoa(struct in_addr a)
{
    static char buf[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &a, buf, sizeof buf);
    return buf;
}
