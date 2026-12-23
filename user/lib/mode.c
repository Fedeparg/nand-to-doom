#include "mode.h"

int mode_apply(const char *spec, unsigned *mode, int is_dir, unsigned umask_bits)
{
    const char *p = spec;
    unsigned m = *mode & 07777;

    if (*p >= '0' && *p <= '7') {
        unsigned v = 0;
        for (; *p >= '0' && *p <= '7'; p++)
            if ((v = v * 8 + (unsigned)(*p - '0')) > 07777)
                return -1;
        if (*p)
            return -1;
        *mode = v;
        return 0;
    }
    do {
        unsigned who = 0, limit;

        for (;; p++) {
            if (*p == 'u')
                who |= 04700;
            else if (*p == 'g')
                who |= 02070;
            else if (*p == 'o')
                who |= 01007;
            else if (*p == 'a')
                who |= 07777;
            else
                break;
        }
        limit = who ? 07777 : ~umask_bits & 07777;
        if (!who)
            who = 07777;
        if (*p != '+' && *p != '-' && *p != '=')
            return -1;
        while (*p == '+' || *p == '-' || *p == '=') {
            char op = *p++;
            unsigned bits = 0;

            if (*p == 'u' || *p == 'g' || *p == 'o') {      /* copy another class */
                unsigned from = *p == 'u' ? m >> 6 : *p == 'g' ? m >> 3 : m;
                bits = (from & 7) * 0111;
                p++;
            } else {
                for (;; p++) {
                    if (*p == 'r')
                        bits |= 0444;
                    else if (*p == 'w')
                        bits |= 0222;
                    else if (*p == 'x')
                        bits |= 0111;
                    else if (*p == 'X')
                        bits |= is_dir || (m & 0111) ? 0111 : 0;
                    else if (*p == 's')
                        bits |= 06000;
                    else if (*p == 't')
                        bits |= 01000;
                    else
                        break;
                }
            }
            bits &= who & limit;
            if (op == '+')
                m |= bits;
            else if (op == '-')
                m &= ~bits;
            else
                m = (m & ~who) | bits;
        }
    } while (*p == ',' && *++p);
    if (*p)
        return -1;
    *mode = m;
    return 0;
}
