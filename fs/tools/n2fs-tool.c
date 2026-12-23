/* n2fs-tool: look into an n2fs image and change it from outside. */
#include "common.h"

static struct n2fs *fs;

static void usage(void)
{
    fprintf(stderr,
            "usage: n2fs-tool [-o offset] [-s size] [-T time] image command\n"
            "  info                     sizes and free space\n"
            "  ls [-R] [path]           list\n"
            "  stat path                all attributes\n"
            "  cat path                 contents to stdout\n"
            "  extract path hostpath    copy a file or a tree out\n"
            "  put hostpath path        copy a file or a tree in (replaces a file)\n"
            "  mkdir path | rm path     rm also removes empty directories\n"
            "Symbolic links are never followed.\n");
    exit(8);
}

/* Resolve all but the last component. *name points into path; "" for the root. */
static uint32_t parent_of(const char *path, char *name)
{
    uint32_t dir = N2FS_ROOT_INO;
    const char *p = path;
    size_t n;
    int r;

    name[0] = 0;
    for (;;) {
        while (*p == '/')
            p++;
        if (!*p)
            return dir;
        if (name[0]) {
            r = n2fs_lookup(fs, dir, name, strlen(name), &dir);
            if (r)
                die_err("cannot find", path, r);
        }
        n = strcspn(p, "/");
        if (n > N2FS_NAME_MAX)
            die("name too long", path);
        memcpy(name, p, n);
        name[n] = 0;
        p += n;
    }
}

static uint32_t resolve(const char *path)
{
    char name[N2FS_NAME_MAX + 1];
    uint32_t ino = parent_of(path, name);
    int r;
    if (name[0]) {
        r = n2fs_lookup(fs, ino, name, strlen(name), &ino);
        if (r)
            die_err("cannot find", path, r);
    }
    return ino;
}

static void attr(uint32_t ino, struct n2fs_attr *a)
{
    int r = n2fs_getattr(fs, ino, a);
    if (r)
        die_err("cannot read an inode", "", r);
}

static int is_type(const struct n2fs_attr *a, uint32_t type)
{
    return (a->mode & N2D_S_IFMT) == type;
}

static void print_entry(uint32_t ino, const char *name)
{
    struct n2fs_attr a;
    char target[N2FS_SYMLINK_MAX + 1];
    int n;
    attr(ino, &a);
    printf("%6lu %c%04lo %3lu %4lu %4lu %10lu %s", (unsigned long)ino, "?pc?d?b?-?l?s???"[a.mode >> 12 & 15],
           (unsigned long)(a.mode & 07777), (unsigned long)a.nlink, (unsigned long)a.uid, (unsigned long)a.gid,
           (unsigned long)a.size, name);
    if (is_type(&a, N2D_S_IFLNK)) {
        n = n2fs_readlink(fs, ino, target, N2FS_SYMLINK_MAX);
        if (n > 0)
            printf(" -> %.*s", n, target);
    }
    printf("\n");
}

static void list(uint32_t ino, const char *path, int recursive)
{
    struct n2fs_attr a;
    struct n2fs_dirent e;
    uint32_t cookie = 0;
    char *sub;
    int r;

    attr(ino, &a);
    if (!is_type(&a, N2D_S_IFDIR)) {
        print_entry(ino, path);
        return;
    }
    while ((r = n2fs_readdir(fs, ino, &cookie, &e)) == 1) {
        if (cookie <= 2)
            continue;              /* . and .. */
        if (!recursive) {
            print_entry(e.ino, e.name);
            continue;
        }
        sub = join(path, e.name);
        print_entry(e.ino, sub);
        if (e.type == N2D_S_IFDIR >> 12)
            list(e.ino, sub, 1);
        free(sub);
    }
    if (r)
        die_err("cannot read directory", path, r);
}

static void copy_out(uint32_t ino, const char *path, FILE *f)
{
    static unsigned char buf[65536];
    uint64_t off = 0;
    int32_t n;
    while ((n = n2fs_read(fs, ino, off, buf, sizeof buf)) > 0) {
        if (fwrite(buf, 1, (size_t)n, f) != (size_t)n)
            die("write error", path);
        off += (uint32_t)n;
    }
    if (n < 0)
        die_err("cannot read", path, n);
}

static void extract(uint32_t ino, const char *host)
{
    struct n2fs_attr a;
    struct n2fs_dirent e;
    uint32_t cookie = 2;
    char target[N2FS_SYMLINK_MAX + 1], *sub;
    FILE *f;
    int n;

    attr(ino, &a);
    switch (a.mode & N2D_S_IFMT) {
    case N2D_S_IFREG:
        f = fopen(host, "wb");
        if (!f)
            die("cannot create", host);
        copy_out(ino, host, f);
        if (fclose(f))
            die("write error", host);
        host_chmod(host, a.mode & 0777);
        break;
    case N2D_S_IFDIR:
        if (host_mkdir(host, 0755))
            die("cannot create directory", host);
        while ((n = n2fs_readdir(fs, ino, &cookie, &e)) == 1) {
            /* The image is not trusted to have sane names. */
            if (strchr(e.name, '/') || strcmp(e.name, ".") == 0 || strcmp(e.name, "..") == 0)
                die("bad name in the image under", host);
            sub = join(host, e.name);
            extract(e.ino, sub);
            free(sub);
        }
        if (n)
            die_err("cannot read directory", host, n);
        host_chmod(host, a.mode & 0777);
        break;
    case N2D_S_IFLNK:
        n = n2fs_readlink(fs, ino, target, N2FS_SYMLINK_MAX);
        if (n < 0)
            die_err("cannot read link", host, n);
        target[n] = 0;
        if (host_symlink(target, host))
            die("cannot create symbolic link", host);
        break;
    default:
        fprintf(stderr, "%s: skipping special file %s\n", tool, host);
    }
}

static void put(const char *host, const char *path)
{
    char name[N2FS_NAME_MAX + 1];
    struct host_info hi;
    struct n2fs_attr a;
    uint32_t dir, ino;
    int r;

    if (host_stat(host, &hi) || (hi.type != 'f' && hi.type != 'd'))
        die("not a file or directory", host);
    dir = parent_of(path, name);
    if (!name[0]) {
        if (hi.type != 'd')
            die("needs a name", path);
        copy_in_tree(fs, host, dir);
        return;
    }
    r = n2fs_lookup(fs, dir, name, strlen(name), &ino);
    if (r == 0) {
        attr(ino, &a);
        if (hi.type == 'd') {
            if (!is_type(&a, N2D_S_IFDIR))
                die("exists and is not a directory", path);
            copy_in_tree(fs, host, ino);
            return;
        }
        r = n2fs_unlink(fs, dir, name, strlen(name));
        if (r)
            die_err("cannot replace", path, r);
    }
    if (hi.type == 'f') {
        copy_in_file(fs, host, dir, name, hi.mode);
        return;
    }
    r = n2fs_mkdir(fs, dir, name, strlen(name), hi.mode, 0, 0, &ino);
    if (r)
        die_err("cannot create", path, r);
    copy_in_tree(fs, host, ino);
}

int main(int argc, char **argv)
{
    struct image im;
    struct region rg;
    struct n2fs_mount_opts mo;
    struct n2fs_statfs sf;
    struct n2fs_attr a;
    char name[N2FS_NAME_MAX + 1];
    uint32_t dir, ino;
    int64_t time = 0;
    const char *cmd;
    int i, n, r = 0, writes;

    tool = "n2fs-tool";
    memset(&rg, 0, sizeof rg);
    memset(&mo, 0, sizeof mo);
    for (i = 1; i + 1 < argc && argv[i][0] == '-'; i += 2) {
        if (strcmp(argv[i], "-o") == 0) {
            rg.has_offset = 1;
            rg.offset = parse_size(argv[i + 1]);
        } else if (strcmp(argv[i], "-s") == 0) {
            rg.has_size = 1;
            rg.size = parse_size(argv[i + 1]);
        } else if (strcmp(argv[i], "-T") == 0) {
            time = (int64_t)strtoul(argv[i + 1], 0, 0);
        } else {
            usage();
        }
    }
    if (i + 1 >= argc)
        usage();
    cmd = argv[i + 1];
    writes = strcmp(cmd, "put") == 0 || strcmp(cmd, "mkdir") == 0 || strcmp(cmd, "rm") == 0;
    image_open(&im, argv[i], &rg, writes, 0);
    im.time = time;
    mo.flags = writes ? 0 : N2FS_MOUNT_RDONLY;
    mo.cache_blocks = 1024;
    r = n2fs_mount(&im.port, &mo, &fs);
    if (r)
        die_err("cannot mount", argv[i], r);
    argv += i + 2;
    n = argc - i - 2;

    if (strcmp(cmd, "info") == 0 && n == 0) {
        n2fs_statfs(fs, &sf);
        printf("block size %lu, %lu data blocks (%lu free), %lu inodes (%lu free)\n", (unsigned long)sf.block_size,
               (unsigned long)sf.total_blocks, (unsigned long)sf.free_blocks, (unsigned long)sf.total_inodes,
               (unsigned long)sf.free_inodes);
    } else if (strcmp(cmd, "ls") == 0 && n <= 2) {
        int rec = n > 0 && strcmp(argv[0], "-R") == 0;
        const char *path = n > rec ? argv[rec] : "/";
        if (n == 2 && !rec)
            usage();
        list(resolve(path), path, rec);
    } else if (strcmp(cmd, "stat") == 0 && n == 1) {
        ino = resolve(argv[0]);
        attr(ino, &a);
        print_entry(ino, argv[0]);
        printf("blocks %lu generation %lu rdev %lu atime %ld mtime %ld ctime %ld\n", (unsigned long)a.blocks,
               (unsigned long)a.generation, (unsigned long)a.rdev, (long)a.atime, (long)a.mtime, (long)a.ctime);
    } else if (strcmp(cmd, "cat") == 0 && n == 1) {
        copy_out(resolve(argv[0]), argv[0], stdout);
        if (fflush(stdout))
            die("write error", 0);
    } else if (strcmp(cmd, "extract") == 0 && n == 2) {
        extract(resolve(argv[0]), argv[1]);
    } else if (strcmp(cmd, "put") == 0 && n == 2) {
        put(argv[0], argv[1]);
    } else if (strcmp(cmd, "mkdir") == 0 && n == 1) {
        dir = parent_of(argv[0], name);
        r = n2fs_mkdir(fs, dir, name, strlen(name), 0755, 0, 0, &ino);
        if (r)
            die_err("cannot create", argv[0], r);
    } else if (strcmp(cmd, "rm") == 0 && n == 1) {
        dir = parent_of(argv[0], name);
        r = n2fs_unlink(fs, dir, name, strlen(name));
        if (r == -N2D_EISDIR)
            r = n2fs_rmdir(fs, dir, name, strlen(name));
        if (r)
            die_err("cannot remove", argv[0], r);
    } else {
        usage();
    }
    r = n2fs_unmount(fs);
    if (r)
        die_err("cannot write", "the image", r);
    image_close(&im);
    return 0;
}
