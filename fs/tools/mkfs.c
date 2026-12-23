/* mkfs.n2fs: format a region of an image file. The result depends only on the
 * arguments and on the contents of the source tree, so images are reproducible. */
#include "common.h"

static void usage(void)
{
    fprintf(stderr,
            "usage: mkfs.n2fs [-o offset] [-s size] [-d dir] [-i inodes] [-j journal_blocks] [-T time] [-U id] image\n"
            "  sizes in bytes, or with suffix s (sectors), K, M, G\n"
            "  default region: the one in the N2DDISK1 header, else the whole file\n"
            "  -d  copy this host directory into the root\n"
            "  -T  Unix time for all timestamps (default 0)\n");
    exit(8);
}

int main(int argc, char **argv)
{
    struct image im;
    struct region rg;
    struct n2fs_format_opts fo;
    struct n2fs_mount_opts mo;
    struct n2fs_statfs sf;
    struct n2fs *fs;
    const char *dir = 0, *arg;
    int i, r;

    tool = "mkfs.n2fs";
    memset(&rg, 0, sizeof rg);
    memset(&fo, 0, sizeof fo);
    memset(&mo, 0, sizeof mo);
    for (i = 1; i < argc && argv[i][0] == '-'; i += 2) {
        if (!argv[i][1] || argv[i][2] || i + 1 >= argc)
            usage();
        arg = argv[i + 1];
        switch (argv[i][1]) {
        case 'o': rg.has_offset = 1; rg.offset = parse_size(arg); break;
        case 's': rg.has_size = 1; rg.size = parse_size(arg); break;
        case 'd': dir = arg; break;
        case 'i': fo.inodes = (uint32_t)parse_size(arg); break;
        case 'j': fo.journal_blocks = (uint32_t)parse_size(arg); break;
        case 'T': fo.time = (int64_t)strtoul(arg, 0, 0); break;
        case 'U': fo.fs_id = strtoul(arg, 0, 0); break;
        default: usage();
        }
    }
    if (i + 1 != argc)
        usage();
    image_open(&im, argv[i], &rg, 1, 1);
    im.time = fo.time;
    r = n2fs_format(&im.port, &fo);
    if (r)
        die_err("cannot format", argv[i], r);
    mo.cache_blocks = 1024;
    r = n2fs_mount(&im.port, &mo, &fs);
    if (r)
        die_err("cannot mount", argv[i], r);
    if (dir)
        copy_in_tree(fs, dir, N2FS_ROOT_INO);
    n2fs_statfs(fs, &sf);
    r = n2fs_unmount(fs);
    if (r)
        die_err("cannot write", argv[i], r);
    image_close(&im);
    printf("%s: n2fs, %lu KiB free of %lu, %lu inodes free of %lu\n", argv[i], (unsigned long)sf.free_blocks * 4,
           (unsigned long)sf.total_blocks * 4, (unsigned long)sf.free_inodes, (unsigned long)sf.total_inodes);
    return 0;
}
