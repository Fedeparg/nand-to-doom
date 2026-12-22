/* System V / GNU ar format constants, shared by nar and nld. */
#ifndef N2D_ARFMT_H
#define N2D_ARFMT_H

#define AR_MAGIC "!<arch>\n"
#define AR_MAGIC_LEN 8u
#define AR_HDR_SIZE 60u
/* Header fields: name[16] mtime[12] uid[6] gid[6] mode[8] size[10] fmag[2]. */
#define AR_SIZE_OFF 48u
#define AR_FMAG_OFF 58u

#include <stdint.h>

/* The symbol index is big-endian, unlike everything else in the toolchain. */
static inline uint32_t get32be(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Parse the decimal size field; returns 0 if malformed. */
static inline int ar_member_size(const unsigned char *hdr, uint32_t *size)
{
    uint32_t n = 0;
    int i, digits = 0;
    if (hdr[AR_FMAG_OFF] != '`' || hdr[AR_FMAG_OFF + 1] != '\n')
        return 0;
    for (i = 0; i < 10 && hdr[AR_SIZE_OFF + i] >= '0' && hdr[AR_SIZE_OFF + i] <= '9'; i++) {
        if (n > 0x19999998u)
            return 0;
        n = n * 10 + (uint32_t)(hdr[AR_SIZE_OFF + i] - '0');
        digits++;
    }
    *size = n;
    return digits > 0;
}

#endif
