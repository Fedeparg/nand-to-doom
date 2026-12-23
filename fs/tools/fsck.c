/* fsck.n2fs: check an n2fs. Exit status: 0 clean, 1 replayed the journal and
 * now clean (-r) or repaired and now clean (-y), 4 problems found, 8 could not run. */
#include "common.h"

static void print(void *ctx, const char *line)
{
    (void)ctx;
    printf("%s\n", line);
}

int main(int argc, char **argv)
{
    struct image im;
    struct region rg;
    struct n2fs_check_result res;
    struct n2fs *fs;
    int i, k, verbose = 0, replay = 0, repair = 0, fixed = 0, r;

    tool = "fsck.n2fs";
    memset(&rg, 0, sizeof rg);
    for (i = 1; i < argc && argv[i][0] == '-'; i++) {
        if (strcmp(argv[i], "-v") == 0) {
            verbose = 1;
        } else if (strcmp(argv[i], "-r") == 0) {
            replay = 1;
        } else if (strcmp(argv[i], "-y") == 0) {
            repair = 1;
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            rg.has_offset = 1;
            rg.offset = parse_size(argv[++i]);
        } else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            rg.has_size = 1;
            rg.size = parse_size(argv[++i]);
        } else {
            break;
        }
    }
    if (i + 1 != argc || argv[i][0] == '-') {
        fprintf(stderr, "usage: fsck.n2fs [-v] [-r] [-y] [-o offset] [-s size] image\n"
                        "  -v  details   -r  if clean, replay the journal and free orphans (writes)\n"
                        "  -y  first restore the superblock copies and the journal header (writes)\n");
        return 8;
    }
    image_open(&im, argv[i], &rg, replay || repair, 0);
    if (repair) {
        fixed = n2fs_repair(&im.port);
        if (fixed > 0)
            printf("%d sectors restored\n", fixed);
        else if (fixed < 0)
            printf("no repair is possible\n");
    }
    for (k = 0; ; k++) {
        r = n2fs_check(&im.port, verbose, print, 0, &res);
        if (r < 0)
            die_err("cannot check", argv[i], r);
        if (r || !replay || k || (!res.journal_txns && !res.orphans))
            break;
        r = n2fs_mount(&im.port, 0, &fs);
        if (!r)
            r = n2fs_unmount(fs);
        if (r)
            die_err("cannot replay the journal", argv[i], r);
        printf("journal replayed\n");
    }
    image_close(&im);
    if (verbose || r) {
        printf("%lu files, %lu directories, %lu symlinks, %lu special\n", (unsigned long)res.files,
               (unsigned long)res.dirs, (unsigned long)res.symlinks, (unsigned long)res.others);
        printf("%lu blocks used, %lu free\n", (unsigned long)res.used_blocks, (unsigned long)res.free_blocks);
    }
    if (r) {
        printf("%s: %d problems\n", argv[i], r);
        return 4;
    }
    printf("%s: clean", argv[i]);
    if (res.journal_txns)
        printf(", %lu transactions to replay", (unsigned long)res.journal_txns);
    if (res.orphans)
        printf(", %lu unlinked files to free", (unsigned long)res.orphans);
    printf("\n");
    return k || fixed > 0 ? 1 : 0;
}
