/* Execution profile of an RV32IMA user program: which code the retired instructions
 * belong to. A slow, simple interpreter with the system calls the benchmarks need.
 *   gcc -O2 -o profile profile.c
 *   profile [-n MAX] [-m MAP] [-t TOP] [-a ADDR-ADDR] [-i NAME,NAME...] prog args...
 * -m: linker map of nld, to print names of input files and symbols; -a: counts per
 * instruction address in a range instead of per symbol; -i: calls of these functions and
 * the instructions until they return, whatever they call (not nested in each other). Output goes to stderr. */
#define _DEFAULT_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;

#define RAM (256u << 20)
#define STACK_TOP 0x80000000u           /* the last 16 MB of RAM appear below this */
static unsigned char *ram;
static u32 x[32], pc, brk0, brkp;
static u64 *hits, steps, limit = ~(u64)0;
static u32 text_end;

struct whole { u32 addr, ret, sp; u64 n, calls, since; const char *name; };     /* -i */
static struct whole whole[64];
static int nwhole, inside = -1;

static void enter_or_leave(void)
{
    int k;

    if (inside >= 0) {
        if (pc == whole[inside].ret && x[2] == whole[inside].sp) {
            whole[inside].n += steps - whole[inside].since;
            inside = -1;
        }
        return;
    }
    for (k = 0; k < nwhole; k++)
        if (pc == whole[k].addr) {
            whole[k].ret = x[1];
            whole[k].sp = x[2];
            whole[k].since = steps;
            whole[k].calls++;
            inside = k;
        }
}

static unsigned char *at(u32 a)
{
    if (a >= STACK_TOP - (16u << 20) && a < STACK_TOP)
        a -= STACK_TOP - RAM;
    if (a < 4096 || a >= RAM) {
        fprintf(stderr, "profile: bad address %x at pc %x\n", a, pc);
        exit(1);
    }
    return ram + a;
}

static u32 rd32(u32 a) { u32 v; memcpy(&v, at(a), 4); return v; }

static u32 syscall_(u32 n)
{
    u32 a = x[10], b = x[11], c = x[12];
    long r;

    switch (n) {
    case 63: r = read((int)a, at(b), c); return (u32)r;
    case 64: r = write((int)a, at(b), c); return (u32)r;
    case 56: r = open((char *)at(b), (int)(c & ~0x10000u), x[13]); return r < 0 ? (u32)-2 : (u32)r;
    case 57: return (u32)close((int)a);
    case 62: r = lseek((int)a, (s32)b, (int)c); return (u32)r;
    case 80: case 79: {
        struct stat s;
        u32 w[16] = {0};
        r = n == 80 ? fstat((int)a, &s) : stat((char *)at(b), &s);
        if (r < 0)
            return (u32)-2;
        w[2] = s.st_mode;
        w[7] = (u32)s.st_size;
        w[8] = 4096;
        memcpy(at(n == 80 ? b : c), w, sizeof w);
        return 0;
    }
    case 113: {
        u64 t = steps * 10;             /* 100 MHz */
        u32 w[4];
        w[0] = (u32)(t / 1000000000u);
        w[1] = w[3] = 0;
        w[2] = (u32)(t % 1000000000u);
        memcpy(at(b), w, 16);
        return 0;
    }
    case 214:
        if (a >= brk0 && a < RAM - (16u << 20))
            brkp = a;
        return brkp;
    default:
        return (u32)-38;
    }
}

static int run(void)
{
    while (steps < limit) {
        u32 i, a, b, d, r = 0, f3, npc = pc + 4;
        s32 imm;
        memcpy(&i, ram + pc, 4);
        hits[pc >> 2]++;
        steps++;
        if (nwhole)
            enter_or_leave();
        a = x[i >> 15 & 31];
        b = x[i >> 20 & 31];
        d = i >> 7 & 31;
        f3 = i >> 12 & 7;
        imm = (s32)i >> 20;
        switch (i & 127) {
        case 0x37: r = i & 0xfffff000u; break;
        case 0x17: r = pc + (i & 0xfffff000u); break;
        case 0x6f:
            r = npc;
            npc = pc + (((u32)((s32)i >> 31) << 20) | (i & 0xff000) | (i >> 9 & 0x800) | (i >> 20 & 0x7fe));
            break;
        case 0x67: r = npc; npc = (a + (u32)imm) & ~1u; break;
        case 0x63: {
            int t;
            switch (f3) {
            case 0: t = a == b; break;
            case 1: t = a != b; break;
            case 4: t = (s32)a < (s32)b; break;
            case 5: t = (s32)a >= (s32)b; break;
            case 6: t = a < b; break;
            default: t = a >= b; break;
            }
            if (t)
                npc = pc + (((u32)((s32)i >> 31) << 12) | (i << 4 & 0x800) | (i >> 20 & 0x7e0) | (i >> 7 & 0x1e));
            d = 0;
            break;
        }
        case 0x03: {
            unsigned char *p = at(a + (u32)imm);
            switch (f3) {
            case 0: r = (u32)(s32)(signed char)p[0]; break;
            case 1: r = (u32)(s32)(int16_t)(p[0] | p[1] << 8); break;
            case 2: memcpy(&r, p, 4); break;
            case 4: r = p[0]; break;
            default: r = p[0] | (u32)p[1] << 8; break;
            }
            break;
        }
        case 0x23: {
            unsigned char *p = at(a + (u32)(((s32)i >> 25) * 32 + (s32)(i >> 7 & 31)));
            memcpy(p, &b, f3 == 0 ? 1 : f3 == 1 ? 2 : 4);
            d = 0;
            break;
        }
        case 0x13: b = (u32)imm;
            /* fall through */
        case 0x33:
            if ((i & 127) == 0x33 && i >> 25 == 1) {
                switch (f3) {
                case 0: r = a * b; break;
                case 1: r = (u32)((int64_t)(s32)a * (s32)b >> 32); break;
                case 2: r = (u32)((int64_t)(s32)a * (int64_t)(u64)b >> 32); break;
                case 3: r = (u32)((u64)a * b >> 32); break;
                case 4: r = b == 0 ? ~0u : a == 0x80000000u && b == ~0u ? a : (u32)((s32)a / (s32)b); break;
                case 5: r = b == 0 ? ~0u : a / b; break;
                case 6: r = b == 0 ? a : a == 0x80000000u && b == ~0u ? 0 : (u32)((s32)a % (s32)b); break;
                default: r = b == 0 ? a : a % b; break;
                }
                break;
            }
            switch (f3) {
            case 0: r = (i & 127) == 0x33 && i >> 30 & 1 ? a - b : a + b; break;
            case 1: r = a << (b & 31); break;
            case 2: r = (s32)a < (s32)b; break;
            case 3: r = a < b; break;
            case 4: r = a ^ b; break;
            case 5: r = i >> 30 & 1 ? (u32)((s32)a >> (b & 31)) : a >> (b & 31); break;
            case 6: r = a | b; break;
            default: r = a & b; break;
            }
            break;
        case 0x0f: d = 0; break;
        case 0x73:
            if (i != 0x73 || x[17] == 93 || x[17] == 94)
                return i == 0x73 ? (int)x[10] : 1;
            r = syscall_(x[17]);
            d = 10;
            break;
        default:
            fprintf(stderr, "profile: instruction %08x at %x\n", i, pc);
            return 1;
        }
        if (d)
            x[d] = r;
        pc = npc;
    }
    return 0;
}

struct sym { u32 addr; char name[56]; u64 n; };
static struct sym syms[60000];
static int nsyms;

static int by_addr(const void *p, const void *q)
{
    const struct sym *a = p, *b = q;
    return a->addr < b->addr ? -1 : a->addr > b->addr;
}
static int by_count(const void *p, const void *q)
{
    const struct sym *a = p, *b = q;
    return a->n > b->n ? -1 : a->n < b->n;
}

static void add_sym(u32 addr, const char *name)
{
    if (addr < text_end && nsyms < 60000 && name[0] != '.') {
        syms[nsyms].addr = addr;
        snprintf(syms[nsyms++].name, 56, "%s", name);
    }
}

int main(int argc, char **argv)
{
    FILE *f;
    unsigned char h[52];
    u32 entry, phoff, lo = 0, hi = 0, sp, shoff;
    int i, k, top = 30, n, c, status;
    const char *map = NULL;
    char *list = NULL;

    while ((c = getopt(argc, argv, "+n:m:t:a:i:")) != -1)
        if (c == 'n') limit = strtoull(optarg, NULL, 0);
        else if (c == 'm') map = optarg;
        else if (c == 't') top = atoi(optarg);
        else if (c == 'i') list = optarg;
        else if (c == 'a') sscanf(optarg, "%x-%x", &lo, &hi);
        else return 2;
    if (optind >= argc || !(f = fopen(argv[optind], "rb")) || fread(h, 1, 52, f) != 52)
        return 2;
    ram = calloc(RAM, 1);
    memcpy(&entry, h + 24, 4);
    memcpy(&phoff, h + 28, 4);
    memcpy(&shoff, h + 32, 4);
    for (i = 0; i < (h[44] | h[45] << 8); i++) {
        u32 p[8];
        fseek(f, (long)phoff + 32 * i, SEEK_SET);
        if (fread(p, 4, 8, f) != 8 || p[0] != 1)
            continue;
        fseek(f, (long)p[1], SEEK_SET);
        if (fread(ram + p[2], 1, p[4], f) != p[4])
            return 2;
        if (p[2] + p[5] > brk0)
            brk0 = p[2] + p[5];
        if (p[6] & 1)
            text_end = p[2] + p[5];
    }
    hits = calloc(text_end / 4 + 1, 8);
    n = h[48] | h[49] << 8;
    for (i = 0; i < n; i++) {           /* symbols */
        u32 s[10], t[10], e[4];
        fseek(f, (long)shoff + 40 * i, SEEK_SET);
        if (fread(s, 4, 10, f) != 10 || s[1] != 2)
            continue;
        fseek(f, (long)shoff + 40 * (long)s[6], SEEK_SET);
        if (fread(t, 4, 10, f) != 10)
            continue;
        char *names = malloc(t[5] + 1);
        fseek(f, (long)t[4], SEEK_SET);
        if (fread(names, 1, t[5], f) != t[5])
            continue;
        for (k = 0; k < (int)(s[5] / 16); k++) {
            fseek(f, (long)s[4] + 16 * k, SEEK_SET);
            if (fread(e, 4, 4, f) == 4 && (e[3] & 15) <= 2 && e[0] < t[5])
                add_sym(e[1], names + e[0]);
        }
    }
    if (map && (f = fopen(map, "r"))) {
        char line[1000], name[600];
        unsigned addr;
        while (fgets(line, sizeof line, f))
            if (sscanf(line, " %x %599s", &addr, name) == 2)
                add_sym(addr, name);
    }
    for (list = list ? strtok(list, ",") : NULL; list && nwhole < 64; list = strtok(NULL, ","))
        for (i = 0; i < nsyms; i++)
            if (strcmp(syms[i].name, list) == 0) {
                whole[nwhole].name = list;
                whole[nwhole++].addr = syms[i].addr;
                break;
            }
    brk0 = brkp = (brk0 + 4095) & ~4095u;
    sp = STACK_TOP;
    u32 args[100];
    n = 0;
    for (i = optind; i < argc && n < 90; i++) {
        sp -= (u32)strlen(argv[i]) + 1;
        strcpy((char *)at(sp), argv[i]);
        args[n++] = sp;
    }
    sp = (sp - 4u * (u32)(n + 4)) & ~15u;
    memcpy(at(sp), &n, 4);
    for (i = 0; i < n; i++)
        memcpy(at(sp + 4 + 4 * (u32)i), &args[i], 4);
    x[2] = sp;
    pc = entry;
    status = run();
    fflush(stdout);
    fprintf(stderr, "%llu instructions\n", (unsigned long long)steps);
    for (i = 0; i < nwhole; i++)
        fprintf(stderr, "%5.1f%% %12llu in %6llu calls of %s\n", 100.0 * (double)whole[i].n / (double)steps,
                (unsigned long long)whole[i].n, (unsigned long long)whole[i].calls, whole[i].name);
    if (hi) {
        for (; lo < hi; lo += 4)
            fprintf(stderr, "%6x %12llu %08x\n", lo, (unsigned long long)hits[lo / 4], rd32(lo));
        return status;
    }
    qsort(syms, (size_t)nsyms, sizeof *syms, by_addr);
    for (i = 0, k = -1; i < (int)(text_end / 4); i++) {
        while (k + 1 < nsyms && syms[k + 1].addr <= 4u * (u32)i)
            k++;
        if (k >= 0)
            syms[k].n += hits[i];
    }
    qsort(syms, (size_t)nsyms, sizeof *syms, by_count);
    for (i = 0; i < top && i < nsyms && syms[i].n; i++)
        fprintf(stderr, "%5.1f%% %12llu %6x %s\n", 100.0 * (double)syms[i].n / (double)steps,
                (unsigned long long)syms[i].n, syms[i].addr, syms[i].name);
    return status;
}
