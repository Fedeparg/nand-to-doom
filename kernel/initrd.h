/* Initial file tree, linked into the kernel. Format ("N2DINIT1"), all words
 * little-endian and everything 4-byte aligned:
 *   8 bytes magic, then entries { u32 mode; u32 name_len; u32 size;
 *   name (padded with zeros), contents (padded) }, ended by mode = 0.
 * Names are absolute paths without the leading slash; parents come first.
 * Written by kernel/tools/mkinitrd.c. */
#ifndef K_INITRD_H
#define K_INITRD_H
#define INITRD_MAGIC "N2DINIT1"
#define INITRD_MAGIC_LEN 8
#endif
