#include "common.h"

const char *tool = "n2fs";

void die(const char *what, const char *arg)
{
    fprintf(stderr, "%s: %s%s%s\n", tool, what, arg ? ": " : "", arg ? arg : "");
    exit(8);
}

const char *err_name(int err)
{
    static char buf[32];
    switch (err < 0 ? -err : err) {
    case N2D_ENOENT: return "no such file or directory";
    case N2D_EIO: return "input/output error or damaged file system";
    case N2D_ENOMEM: return "out of memory";
    case N2D_EEXIST: return "already exists";
    case N2D_ENOTDIR: return "not a directory";
    case N2D_EISDIR: return "is a directory";
    case N2D_EINVAL: return "invalid (no n2fs here, or bad parameters)";
    case N2D_EFBIG: return "file too large";
    case N2D_ENOSPC: return "no space left";
    case N2D_EROFS: return "read-only";
    case N2D_ENAMETOOLONG: return "name too long";
    case N2D_ENOTEMPTY: return "directory not empty";
    }
    sprintf(buf, "error %d", err < 0 ? -err : err);
    return buf;
}

void die_err(const char *what, const char *arg, int err)
{
    fprintf(stderr, "%s: %s: %s\n", tool, what, arg);
    die(err_name(err), 0);
}

unsigned long parse_size(const char *s)
{
    char *end;
    unsigned long v = strtoul(s, &end, 0), unit = 1;
    switch (*end) {
    case 0: break;
    case 's': unit = 512; end++; break;
    case 'K': case 'k': unit = 1024; end++; break;
    case 'M': case 'm': unit = 1024ul * 1024; end++; break;
    case 'G': case 'g': unit = 1024ul * 1024 * 1024; end++; break;
    }
    if (end == s || *end || v > (unsigned long)-1 / unit)
        die("bad size", s);
    return v * unit;
}

static int seek(struct image *im, uint32_t sector)
{
    return fseek(im->f, (long)(im->offset + (unsigned long)sector * 512), SEEK_SET);
}

static int img_read(void *ctx, uint32_t sector, uint32_t count, void *buf)
{
    struct image *im = ctx;
    if (seek(im, sector) || fread(buf, 512, count, im->f) != count) {
        clearerr(im->f);
        return -N2D_EIO;
    }
    return 0;
}

static int img_write(void *ctx, uint32_t sector, uint32_t count, const void *buf)
{
    struct image *im = ctx;
    return seek(im, sector) || fwrite(buf, 512, count, im->f) != count ? -N2D_EIO : 0;
}

static int img_flush(void *ctx)
{
    struct image *im = ctx;
    return fflush(im->f) ? -N2D_EIO : 0;
}

static void *img_alloc(void *ctx, size_t n)
{
    (void)ctx;
    return malloc(n);
}

static void img_free(void *ctx, void *p)
{
    (void)ctx;
    free(p);
}

static int64_t img_now(void *ctx)
{
    struct image *im = ctx;
    return im->time;
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

void image_open(struct image *im, const char *path, const struct region *rg, int writable, int create)
{
    unsigned char hdr[512];
    unsigned long bytes, size;
    long end = -1;

    memset(im, 0, sizeof *im);
    im->f = fopen(path, writable ? "r+b" : "rb");
    if (!im->f && create)
        im->f = fopen(path, "w+b");
    if (!im->f)
        die("cannot open", path);
    if (fseek(im->f, 0, SEEK_END) == 0)
        end = ftell(im->f);
    if (end < 0)
        die("cannot seek (image too large for this system?)", path);
    bytes = (unsigned long)end;
    if (rg->has_offset || rg->has_size) {
        im->offset = rg->offset;
        if (!rg->has_size && im->offset >= bytes)
            die("the offset is beyond the end of the image; give a size", path);
        size = rg->has_size ? rg->size : bytes - im->offset;
    } else {
        rewind(im->f);
        size = bytes;
        if (bytes >= 512 && fread(hdr, 1, 512, im->f) == 512 && memcmp(hdr, "N2DDISK1", 8) == 0) {
            im->offset = (unsigned long)le32(hdr + 16) * 512;
            size = (unsigned long)le32(hdr + 20) * 512;
        }
    }
    if (im->offset % 512)
        die("the offset is not a multiple of 512", 0);
    if (size > (unsigned long)-1 - im->offset || im->offset + size > (unsigned long)-1 / 2)
        die("region too large for this system", path);
    if (im->offset + size > bytes) {
        if (!create)
            die("the region goes beyond the end of the image", path);
        if (fseek(im->f, (long)(im->offset + size - 1), SEEK_SET) || fputc(0, im->f) == EOF || fflush(im->f))
            die("cannot extend", path);
    }
    if (size / 512 > 0xFFFFFFFFul)
        size = 0xFFFFFFFFul / 8 * 8 * 512;
    im->sectors = (uint32_t)(size / 512);
    im->port.ctx = im;
    im->port.sectors = im->sectors;
    im->port.read = img_read;
    if (writable) {
        im->port.write = img_write;
        im->port.flush = img_flush;
    }
    im->port.alloc = img_alloc;
    im->port.free = img_free;
    im->port.now = img_now;
}

void image_close(struct image *im)
{
    if (fclose(im->f))
        die("write error on the image", 0);
}
