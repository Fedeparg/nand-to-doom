#ifndef IMAGE_H
#define IMAGE_H

#include "../lib/gfx.h"

struct image { int w, h; color *px; };

/* PNG, BMP or GIF (its first picture), whatever the first bytes say. Transparent parts are laid on
 * the background. 0, or -1 if it is damaged or something else. */
int image_decode(const unsigned char *in, long n, color background, struct image *out);

#endif
