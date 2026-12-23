#ifndef INFLATE_H
#define INFLATE_H
/* zlib data (RFC 1950 and 1951) into a buffer of known size. Returns how many bytes came out, or -1
 * if the data are damaged or do not fit. */
long inflate_zlib(const unsigned char *in, long n, unsigned char *out, long size);
#endif
