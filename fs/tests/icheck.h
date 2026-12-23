/* A second opinion on an n2fs image: written from docs/contracts/FS.md alone,
 * by someone other than the author of check.c, and sharing no code with it. */
#ifndef ICHECK_H
#define ICHECK_H

#include <stddef.h>
#include <stdint.h>

/* Checks the image as a mount would see it (committed transactions applied to a
 * private copy). Returns the number of violations of the contract; the first
 * one is described in msg. */
int icheck(const uint8_t *image, uint32_t sectors, char *msg, size_t msglen);

#endif
