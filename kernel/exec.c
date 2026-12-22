/* execve: static ELF32 executables and #! scripts. The new address space is
 * complete before the old one is touched, so any failure leaves the caller
 * running. */
#include "proc.h"
#include "vfs.h"
#include "vm.h"

#define ARG_BYTES 131072u       /* strings plus pointers */
#define ARG_ORDER 5
#define SHEBANG_DEPTH 4
#define STACK_INITIAL 0x10000u

struct elf_header {
    u8 ident[16];
    u16 type, machine;
    u32 version, entry, phoff, shoff, flags;
    u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};

struct elf_segment { u32 type, offset, vaddr, paddr, filesz, memsz, flags, align; };

#define PT_LOAD 1
#define PF_X 1
#define PF_W 2
#define PF_R 4

/* Argument strings, packed: argv strings first, then envp strings. */
struct args {
    char *buf;
    u32 len;
    u32 argc, envc;
};

static int args_add(struct args *a, const char *s)
{
    u32 n = str_len(s) + 1;
    if (a->len + n > ARG_BYTES) return -N2D_E2BIG;
    memcpy(a->buf + a->len, s, n);
    a->len += n;
    return 0;
}

static int args_from_user(struct args *a, u32 uvec, u32 *count)
{
    u32 p;
    int r;

    if (!uvec) return 0;
    for (;; uvec += 4) {
        if ((uvec & 3) || copy_from_user(&p, uvec, 4) < 0) return -N2D_EFAULT;
        if (!p) return 0;
        if (a->len >= ARG_BYTES) return -N2D_E2BIG;
        r = copy_str_from_user(a->buf + a->len, p, ARG_BYTES - a->len);
        if (r == -N2D_ENAMETOOLONG) return -N2D_E2BIG;
        if (r < 0) return r;
        a->len += (u32)r + 1;
        ++*count;
    }
}

/* Put a string in front of the argument list. */
static int args_prepend(struct args *a, const char *s)
{
    u32 n = str_len(s) + 1;
    if (a->len + n > ARG_BYTES) return -N2D_E2BIG;
    memmove(a->buf + n, a->buf, a->len);
    memcpy(a->buf, s, n);
    a->len += n;
    a->argc++;
    return 0;
}

static void args_drop_first(struct args *a)
{
    u32 n = str_len(a->buf) + 1;
    a->len -= n;
    memmove(a->buf, a->buf + n, a->len);
    a->argc--;
}

static int load_segment(struct vm *vm, struct inode *ip, const struct elf_segment *s)
{
    u32 start = PG_DOWN(s->vaddr), end, prot = 0, off = s->offset, va = s->vaddr, left = s->filesz;
    void *page;
    int r;

    if (s->filesz > s->memsz || s->vaddr + s->memsz < s->vaddr || s->vaddr + s->memsz > USER_MMAP_TOP ||
        s->vaddr < USER_BASE || s->offset + s->filesz < s->offset)
        return -N2D_ENOEXEC;
    end = PG_UP(s->vaddr + s->memsz);
    if (s->flags & PF_R) prot |= N2D_PROT_READ;
    if (s->flags & PF_W) prot |= N2D_PROT_WRITE | N2D_PROT_READ;
    if (s->flags & PF_X) prot |= N2D_PROT_EXEC | N2D_PROT_READ;
    if (!prot) prot = N2D_PROT_READ;
    r = vm_map(vm, start, end - start, prot, 0, 0);
    if (r < 0) return r == -N2D_ENOMEM ? r : -N2D_ENOEXEC;
    page = page_alloc(0);
    if (!page) return -N2D_ENOMEM;
    while (left && r >= 0) {
        u32 c = min_u32(left, PAGE_SIZE - (va & PAGE_MASK));
        r = vfs_read(ip, off, page, c);
        if (r >= 0 && (u32)r != c) r = -N2D_ENOEXEC;
        if (r >= 0) r = vm_poke(vm, va, page, c);
        va += c;
        off += c;
        left -= c;
    }
    page_free(page);
    return r < 0 ? r : 0;
}

static int load_elf(struct vm *vm, struct inode *ip, u32 *entry)
{
    static const u8 ident[7] = { 0x7f, 'E', 'L', 'F', 1, 1, 1 };
    struct elf_header h;
    struct elf_segment s;
    u32 i, top = 0;
    int r = vfs_read(ip, 0, &h, sizeof h);

    if (r < 0) return r;
    if ((u32)r != sizeof h || memcmp(h.ident, ident, sizeof ident) || h.type != 2 || h.machine != 243 ||
        h.phentsize != sizeof s || h.phnum == 0 || h.phnum > 64 || (h.entry & 3))
        return -N2D_ENOEXEC;
    for (i = 0; i < h.phnum; i++) {
        r = vfs_read(ip, h.phoff + i * (u32)sizeof s, &s, sizeof s);
        if (r < 0) return r;
        if ((u32)r != sizeof s) return -N2D_ENOEXEC;
        if (s.type != PT_LOAD || s.memsz == 0) continue;
        r = load_segment(vm, ip, &s);
        if (r < 0) return r;
        top = max_u32(top, PG_UP(s.vaddr + s.memsz));
    }
    if (!top) return -N2D_ENOEXEC;
    vm->brk_start = vm->brk_end = top;
    *entry = h.entry;
    return 0;
}

/* Strings at the top, then the pointer block; returns sp or a negative error. */
static int build_stack(struct vm *vm, const struct args *a, u32 *sp_out)
{
    u32 words = 1 + a->argc + 1 + a->envc + 1;
    u32 strings = (USER_STACK_TOP - a->len) & ~15u;
    u32 sp = (strings - words * 4) & ~15u;
    u32 low = PG_DOWN(sp) - STACK_INITIAL;
    u32 *block, i, n = 0, off = 0;
    int r;

    r = vm_map(vm, low, USER_STACK_TOP - low, N2D_PROT_READ | N2D_PROT_WRITE, AREA_STACK, 0);
    if (r < 0) return r;
    block = kmalloc(words * 4);
    if (!block) return -N2D_ENOMEM;
    block[n++] = a->argc;
    for (i = 0; i < a->argc + a->envc; i++) {
        if (i == a->argc) block[n++] = 0;
        block[n++] = strings + off;
        off += str_len(a->buf + off) + 1;
    }
    if (a->envc == 0) block[n++] = 0;
    block[n++] = 0;
    r = vm_poke(vm, strings, a->buf, a->len);
    if (r == 0) r = vm_poke(vm, sp, block, words * 4);
    kfree(block);
    *sp_out = sp;
    return r;
}

/* First line of a script: "#! interpreter [one argument]". */
static int parse_shebang(char *l, char **interp, char **arg)
{
    char *e;
    l += 2;
    while (*l == ' ' || *l == '\t') l++;
    *interp = l;
    while (*l && *l != ' ' && *l != '\t' && *l != '\n') l++;
    if (l == *interp) return -N2D_ENOEXEC;
    *arg = NULL;
    if (*l == ' ' || *l == '\t') {
        *l++ = 0;
        while (*l == ' ' || *l == '\t') l++;
        e = l;
        while (*e && *e != '\n') e++;
        while (e > l && (e[-1] == ' ' || e[-1] == '\t')) e--;
        *e = 0;
        if (e > l) *arg = l;
    } else {
        *l = 0;
    }
    return 0;
}

static int exec_common(const char *path, struct args *a)
{
    char line[256], script[256], name[16];
    struct inode *ip;
    struct vm *vm, *old;
    u32 entry, sp, i, base;
    int r, depth;

    for (depth = 0;; depth++) {
        char *interp, *arg;

        r = path_lookup(cur->cwd, path, &ip);
        if (r < 0) return r;
        if ((ip->mode & N2D_S_IFMT) != N2D_S_IFREG || !(ip->mode & 0111)) {
            inode_put(ip);
            return -N2D_EACCES;
        }
        for (i = base = 0; path[i]; i++)
            if (path[i] == '/') base = i + 1;
        if (depth == 0) str_copy(name, path + base, sizeof name);
        r = vfs_read(ip, 0, line, sizeof line - 1);
        if (r < 0) {
            inode_put(ip);
            return r;
        }
        line[r] = 0;
        if (r < 2 || line[0] != '#' || line[1] != '!') break;
        inode_put(ip);
        if (depth >= SHEBANG_DEPTH) return -N2D_ELOOP;
        /* argv = interpreter, [argument], script path, original argv[1..] */
        if (str_len(path) >= sizeof script) return -N2D_ENAMETOOLONG;
        str_copy(script, path, sizeof script);
        r = parse_shebang(line, &interp, &arg);
        if (r < 0) return r;
        if (a->argc) args_drop_first(a);
        r = args_prepend(a, script);
        if (r == 0 && arg) r = args_prepend(a, arg);
        if (r == 0) r = args_prepend(a, interp);
        if (r < 0) return r;
        path = a->buf;          /* the interpreter, as argv[0] */
    }

    vm = vm_create();
    r = vm ? load_elf(vm, ip, &entry) : -N2D_ENOMEM;
    inode_put(ip);
    if (r == 0) r = build_stack(vm, a, &sp);
    if (r < 0) {
        if (vm) vm_destroy(vm);
        return r;
    }

    /* Point of no return. */
    old = cur->vm;
    cur->vm = vm;
    vm_use(vm);
    vm_destroy(old);
    icache_flush();
    fds_close_on_exec();
    sig_exec_reset(cur);
    str_copy(cur->name, name, sizeof cur->name);
    memset(cur->tf, 0, sizeof *cur->tf);
    cur->tf->status = SSTATUS_SPIE;
    cur->tf->epc = entry;
    cur->tf->x[R_SP] = sp;
    return 0;
}

int do_execve(const char *path, u32 uargv, u32 uenvp)
{
    struct args a;
    int r;

    memset(&a, 0, sizeof a);
    a.buf = page_alloc(ARG_ORDER);
    if (!a.buf) return -N2D_ENOMEM;
    r = args_from_user(&a, uargv, &a.argc);
    if (r == 0) r = args_from_user(&a, uenvp, &a.envc);
    if (r == 0 && (a.argc + a.envc + 3) * 4 + a.len > ARG_BYTES) r = -N2D_E2BIG;
    if (r == 0) r = exec_common(path, &a);
    page_free(a.buf);
    return r;
}

int kernel_exec(const char *path, const char *const *argv, const char *const *envp)
{
    struct args a;
    int r = 0;

    memset(&a, 0, sizeof a);
    a.buf = page_alloc(ARG_ORDER);
    if (!a.buf) return -N2D_ENOMEM;
    for (; r == 0 && *argv; argv++, a.argc++) r = args_add(&a, *argv);
    for (; r == 0 && *envp; envp++, a.envc++) r = args_add(&a, *envp);
    if (r == 0) r = exec_common(path, &a);
    page_free(a.buf);
    return r;
}
