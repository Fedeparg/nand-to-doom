// Trace-driven cycle model of the chip, for docs/design/chip-write-buffer.md. How to run it: README.md here.
//
//   cpi-model LIBN2D_EMU.SO ROM DISK|- IMAGE|- SKIP WINDOW [TEXT]
//
// The emulator runs the system; every retired instruction and trap of its trace is charged the clock cycles that
// the state machines of rtl/ would need, in each of the configurations of `cfgs`. SKIP ticks run untraced, then
// WINDOW instructions are counted. TEXT is typed at the first shell prompt. FRAMES=N in the environment also waits
// for the Nth frame before the window; ECHO=1 shows the console.
//
// "Today" is the chip as of commit 3f9617c: 16 + 16 TLB entries, the costs in the tables of the design document. The
// chip has 64 + 64 now: that is "L0 TLB 64" and "L10 TLB 64". It is a model, so check it against `n2d-chip --stats`
// (cycles without idle ticks) before believing the rest.
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dlfcn.h>
typedef uint32_t u32; typedef uint64_t u64; typedef uint8_t u8;
typedef struct { u8 kind, prv, rd, st_size; u32 pc, insn, rd_val, st_addr, st_val, cause, tval; } Rec;
#define F(r, n, ...) static r (*n)(__VA_ARGS__);
F(int, n2d_init, u32, u32, u32) F(u8 *, n2d_alloc, u32) F(int, n2d_load_rom, const u8 *, u32) F(int, n2d_disk_attach, u8 *, u32)
F(int, n2d_load_elf, const u8 *, u32) F(int, n2d_load_ram, u32, const u8 *, u32)
F(u32, n2d_run, u32) F(u32, n2d_mtime_lo, void) F(u32, n2d_mtime_hi, void) F(u32, n2d_uart_read, u8 *, u32) F(void, n2d_uart_write, const u8 *, u32)
F(void, n2d_trace_enable, u32) F(u32, n2d_trace_read, Rec *, u32) F(u32, n2d_reg, u32) F(u32, n2d_csr, u32) F(int, n2d_mem_read, u32, u8 *, u32)
F(u32, n2d_fb_seq, void)

enum { ALU, JUMP, BRANCH, LOAD, STORE, LR, SC, AMO, MUL, DIV, CSR, XRET, SFENCE, FENCE, WFI, NCLS };
static const char *cname[] = {"alu","jump","branch","load","store","lr","sc","amo","mul","div","csr","xret","sfence","fence","wfi"};
static u64 ncls[NCLS], ntrap, nirq, npf, dev_st, dev_ld, fb_st, rom_f, blk;
enum { C_BASE, C_LOAD, C_STORE, C_AMO, C_MUL, C_DIV, C_SER, C_TRAP, C_ITLB, C_DTLB, C_IMISS, C_DMISS, C_STALL, C_DEV, NC };
static const char *kname[] = {"base","load","store","lr/sc/amo","mul","div","serial","trap","itlb","dtlb","imiss","dmiss","storestall","device"};

typedef struct {
  const char *name;
  int L, lines, wb, conflict;     // wb: 0 = as today; conflict 0 drain all, 1 drain through match, 2 merge
  int merge;                      // 1: coalesce into a waiting entry of the same word
  int burst;                      // 1: entries are lines, written in a burst of L + words
  int store1, load1, mul1;        // two ports: 1-cycle store / load; 1-cycle multiplication
  int tlb64;                      // 64 + 64 TLB entries, not 16 + 16
  int buf0;                       // L = 0, one port: store buffer in the core of this depth, drained in free bus cycles
  u64 t, ram_free, c[NC], im, dm, ir, dr;
  u32 itag[4096], dtag[4096]; u8 dirty[4096]; int wback; u64 evict;
  struct { u32 a; u64 at; int words; } q[64]; int qn;
  int pend; u64 absorbed, conflicts, merged, fulls, maxq[65];
} Cfg;
static Cfg cfgs[] = {
  {.name="today L=0"},
  {.name="L0 TLB 64", .tlb64=1},
  {.name="L0 core buffer 4", .buf0=4},
  {.name="L0 write port", .store1=1},
  {.name="L0 write port, load 1", .store1=1, .load1=1},
  {.name="L0 same, mul 1", .store1=1, .load1=1, .mul1=1},
  {.name="today L=10", .L=10, .lines=128},
  {.name="L10 TLB 64", .L=10, .lines=128, .tlb64=1},
  {.name="L10 buffer 2", .L=10, .lines=128, .wb=1, .conflict=1},
  {.name="L10 buffer 4", .L=10, .lines=128, .wb=3, .conflict=1},
  {.name="L10 buffer 8", .L=10, .lines=128, .wb=7, .conflict=1},
  {.name="L10 buffer 16", .L=10, .lines=128, .wb=15, .conflict=1},
  {.name="L10 buffer 4 drain-all", .L=10, .lines=128, .wb=3, .conflict=0},
  {.name="L10 buffer 4 forward", .L=10, .lines=128, .wb=3, .conflict=2},
  {.name="L10 buffer 4 merge word", .L=10, .lines=128, .wb=3, .conflict=1, .merge=1},
  {.name="L10 buffer 8 merge word", .L=10, .lines=128, .wb=7, .conflict=1, .merge=1},
  {.name="L10 2 lines burst", .L=10, .lines=128, .wb=1, .conflict=1, .burst=1},
  {.name="L10 4 lines burst", .L=10, .lines=128, .wb=3, .conflict=1, .burst=1},
  {.name="L10 2 lines, 8 beats", .L=10, .lines=128, .wb=1, .conflict=1, .burst=2},
  {.name="L10 4 lines, 8 beats", .L=10, .lines=128, .wb=3, .conflict=1, .burst=2},
  {.name="L10 write-back D$", .L=10, .lines=128, .wback=1},
  {.name="L10 512 lines", .L=10, .lines=512},
  {.name="L10 512 lines buffer 4", .L=10, .lines=512, .wb=3, .conflict=1},
  {.name="L10 buffer 4 + write port", .L=10, .lines=128, .wb=3, .conflict=1, .store1=1},
  {.name="today L=3", .L=3, .lines=128},
  {.name="L3 buffer 4", .L=3, .lines=128, .wb=3, .conflict=1},
  {.name="L3 4 lines burst", .L=3, .lines=128, .wb=3, .conflict=1, .burst=1},
  {.name="today L=30", .L=30, .lines=128},
  {.name="L30 buffer 4", .L=30, .lines=128, .wb=3, .conflict=1},
  {.name="L30 4 lines burst", .L=30, .lines=128, .wb=3, .conflict=1, .burst=1},
};
#define N ((int)(sizeof cfgs / sizeof *cfgs))

static u32 x[32], satp;
static struct { int v; u32 vpn, ppn; } tlb[2][2][64];     // [64 + 64 entries][fetch][index]
static int hits(int size, int fetch, u32 va) {
  u32 vpn = va >> 12, i = vpn & (size ? 63 : 15);
  return tlb[size][fetch][i].v && tlb[size][fetch][i].vpn == vpn;
}

static int isram(u32 pa) { return pa >> 31; }
static void drain(Cfg *g, u64 now) {            // start every write that can start before `now`
  while (g->qn) {
    u64 s = g->q[0].at > g->ram_free ? g->q[0].at : g->ram_free;
    if (s >= now) break;
    g->ram_free = s + g->L + (g->burst == 2 ? 8 : g->burst ? g->q[0].words : 1);
    memmove(g->q, g->q + 1, --g->qn * sizeof *g->q);
  }
}
static u64 force1(Cfg *g) {                      // head starts as soon as the RAM is free; returns its start
  u64 s = g->q[0].at > g->ram_free ? g->q[0].at : g->ram_free;
  g->ram_free = s + g->L + (g->burst == 2 ? 8 : g->burst ? g->q[0].words : 1);
  memmove(g->q, g->q + 1, --g->qn * sizeof *g->q);
  return s;
}
static u64 wbmiss(Cfg *g, u64 c, u32 l, int i) {
  u64 s = g->ram_free > c + 1 ? g->ram_free : c + 1, r = s + g->L + 10;
  g->ram_free = r;
  if (g->dirty[i]) { g->evict++; g->ram_free = r + g->L + 8; }
  g->dtag[i] = l; g->dirty[i] = 0; return r;
}
static u64 rd(Cfg *g, u64 c, u32 pa, int fetch) {    // request in cycle c; returns the cycle with ready = 1
  if (!g->L || !isram(pa)) return c + 1;
  u32 *tags = fetch ? g->itag : g->dtag, l = pa >> 5, i = l & (g->lines - 1);
  if (fetch) g->ir++; else g->dr++;
  if (tags[i] == l) return c + 1;
  if (fetch) g->im++; else g->dm++;
  if (g->wback && !fetch) return wbmiss(g, c, l, i);
  tags[i] = l;
  if (g->wb) {
    drain(g, c + 1);
    int m = -1;
    for (int k = 0; k < g->qn; k++) if ((g->burst ? g->q[k].a : g->q[k].a >> 3) == l) m = k;
    if (m >= 0) { g->conflicts++; if (g->conflict == 0) m = g->qn - 1; if (g->conflict == 2) m = -1; }
    for (; m >= 0; m--) force1(g);
  }
  u64 s = g->ram_free > c + 1 ? g->ram_free : c + 1;
  return g->ram_free = s + g->L + 10;
}
static u64 wr(Cfg *g, u64 c, u32 pa) {
  if (!g->L || !isram(pa)) return c + 1;
  if (g->wback) { u32 l = pa >> 5, i = l & (g->lines - 1); u64 r = c + 1; g->dr++;
    if (g->dtag[i] != l) { g->dm++; r = wbmiss(g, c, l, i); } g->dirty[i] = 1; return r; }
  if (!g->wb) {
    if (g->ram_free <= c) { g->ram_free = c + g->L + 1; return c + 1; }
    u64 s = g->ram_free; g->ram_free = s + g->L + 1; g->fulls++; return s + 1;
  }
  drain(g, c + 1);
  u32 a = g->burst ? pa >> 5 : pa >> 2;
  if (g->merge || g->burst) for (int k = 0; k < g->qn; k++) if (g->q[k].a == a) {
    g->merged++; if (g->burst && g->q[k].words < 8) g->q[k].words++; return c + 1; }
  g->maxq[g->qn]++;
  u64 ready = c + 1;
  if (g->qn == g->wb) { u64 s = force1(g); g->fulls++; ready = s + 1 > ready ? s + 1 : ready; }
  g->q[g->qn].a = a; g->q[g->qn].words = 1; g->q[g->qn++].at = ready;
  return ready;
}
static u32 mem32(u32 a) { u32 v = 0; n2d_mem_read(a, (u8 *)&v, 4); return v; }
static int walk(u32 va, u32 *ppn, u32 pte_a[2]) {     // levels read
  u32 a = ((satp & 0x3fffff) << 12) + (va >> 22) * 4, p = mem32(a);
  pte_a[0] = a;
  if (!(p & 1) || p & 0xa) { *ppn = (p >> 20 << 10) | (va >> 12 & 1023); return 1; }
  a = (p >> 10 << 12) + (va >> 12 & 1023) * 4; pte_a[1] = a; p = mem32(a);
  *ppn = p >> 10; return 2;
}
// Misses of other TLB sizes: direct mapped, 16 << k entries per half; last one 16 x 2 ways, LRU.
struct Way { int v; u32 vpn; };
static struct Way big[2][6][512], two[2][16][2]; static u64 bigm[2][6], twom[2];
static void sizes(u32 va, int f) {
  u32 vpn = va >> 12;
  for (int k = 0; k < 6; k++) { u32 i = vpn & ((16 << k) - 1); if (!big[f][k][i].v || big[f][k][i].vpn != vpn) { bigm[f][k]++; big[f][k][i].v = 1; big[f][k][i].vpn = vpn; } }
  u32 i = vpn & 15; int w = two[f][i][0].v && two[f][i][0].vpn == vpn ? 0 : two[f][i][1].v && two[f][i][1].vpn == vpn ? 1 : 2;
  if (w == 2) { twom[f]++; w = 1; two[f][i][1].v = 1; two[f][i][1].vpn = vpn; }
  if (w == 1) { struct Way t = two[f][i][0]; two[f][i][0] = two[f][i][1]; two[f][i][1] = t; }
}
static u32 translate(u32 va, int fetch, int paging) {
  if (!paging) return va;
  sizes(va, fetch);
  for (int size = 0; size < 2; size++) if (!hits(size, fetch, va)) {
    u32 i = va >> 12 & (size ? 63 : 15), ppn, pa[2]; int lv = walk(va, &ppn, pa);
    tlb[size][fetch][i].v = 1; tlb[size][fetch][i].vpn = va >> 12; tlb[size][fetch][i].ppn = ppn;
    for (int k = 0; k < N; k++) if (cfgs[k].tlb64 == size) {
      Cfg *g = &cfgs[k]; u64 t0 = g->t, t = t0 + (fetch ? 2 : 1);   // WalkReq (after a failed chain and Fetch, or after Exec)
      if (fetch) t = t0 + 1;                                         // t: Fetch state in t0, WalkReq next
      for (int j = 0; j < lv; j++) t = rd(g, t, pa[j], 0) + 1;
      // now in Fetch or DataReq, which issues
      g->c[fetch ? C_ITLB : C_DTLB] += t - t0; g->t = t; if (g->pend) g->pend = g->pend > lv ? g->pend - lv : 0;
    }
  }
  return tlb[0][fetch][va >> 12 & 15].ppn << 12 | (va & 4095);
}
static int cls(u32 i) {
  u32 f3 = i >> 12 & 7;
  switch (i & 127) {
    case 0x6f: case 0x67: return JUMP; case 0x63: return BRANCH; case 0x03: return LOAD; case 0x23: return STORE;
    case 0x33: return i >> 25 == 1 ? f3 & 4 ? DIV : MUL : ALU; case 0x0f: return FENCE;
    case 0x2f: return i >> 27 == 2 ? LR : i >> 27 == 3 ? SC : AMO;
    case 0x73: return f3 ? CSR : i == 0x10500073 ? WFI : i >> 25 == 9 ? SFENCE : XRET;
  } return ALU;
}
// g->t is the cycle in which the fetch of the coming instruction is presented (state Fetch or a chained one).
static int serial_before = 1;
static void one(const Rec *r) {
  int paging = satp >> 31 && r->prv != 3;
  if (r->kind) {                               // trap: Exec (squashed) and Trap; the handler's fetch comes next
    int pf = r->cause == 12 || r->cause == 13 || r->cause == 15;
    ntrap++; nirq += r->cause >> 31; npf += pf;
    for (int k = 0; k < N; k++) { cfgs[k].t += 2 + 1 + 4 * pf; cfgs[k].c[C_TRAP] += 3 + 4 * pf; cfgs[k].pend = 0; }
    serial_before = 1;
    return;
  }
  // ---- fetch. g->t = cycle of the request
  if (paging && !serial_before)                // the chained fetch fails; Fetch follows
    for (int k = 0; k < N; k++) if (!hits(cfgs[k].tlb64, 1, r->pc)) { cfgs[k].t++; cfgs[k].c[C_ITLB]++; }
  u32 pc = translate(r->pc, 1, paging);
  if (!isram(pc)) rom_f++;
  for (int k = 0; k < N; k++) { Cfg *g = &cfgs[k]; u64 e = rd(g, g->t, pc, 1); g->c[C_IMISS] += e - g->t - 1; g->c[C_BASE]++; g->t = e; }
  // ---- now in Exec at g->t
  int c = cls(r->insn); ncls[c]++;
  u32 rs1 = x[r->insn >> 15 & 31];
  serial_before = 0;
  if (c == LOAD || c == STORE || c == LR || c == SC || c == AMO) {
    u32 va = rs1 + (c == LOAD ? (u32)((int32_t)r->insn >> 20) : c == STORE ? (u32)(((int32_t)r->insn >> 25 << 5) | (r->insn >> 7 & 31)) : 0);
    if (c == STORE && va != r->st_addr) { static int n; if (n++ < 5) fprintf(stderr, "address %08x %08x\n", va, r->st_addr); }
    u32 pa = translate(va, 0, paging);
    int mem = isram(pa) || pa >> 28 == 5 || (pa >= 0x1000 && pa < 0x11000);
    if (c == STORE && !mem) dev_st++;
    if (c == LOAD && !mem) dev_ld++;
    if (c == STORE && pa >> 28 == 5) fb_st++;
    int cmd = c == STORE && pa == 0x10011008 && (r->st_val == 1 || r->st_val == 2) ? 128 : 0; blk += !!cmd;
    int scfail = c == SC && r->st_size == 0;
    for (int k = 0; k < N; k++) {
      Cfg *g = &cfgs[k]; u64 t = g->t, u;
      if (c == LOAD) { u = rd(g, t, pa, 0); g->c[C_DMISS] += u - t - 1;
        if (g->load1 && mem && u == t + 1) u = t; else g->c[C_LOAD]++;
        g->t = u; }
      else if (c == STORE) { u = wr(g, t, pa); g->c[C_STALL] += u - t - 1; g->c[C_DEV] += cmd;
        if (g->store1 && mem && u == t + 1) u = t; 
        else if (g->buf0 && mem && g->pend < g->buf0) { g->pend++; g->absorbed++; u = t; }
        else g->c[C_STORE]++;
        g->t = u + cmd; }
      else if (scfail) { g->c[C_SER]++; g->t = t + 1; serial_before = 1; }
      else {
        u = c == SC ? wr(g, t, pa) : rd(g, t, pa, 0);
        if (c == AMO) u = wr(g, u + 1, pa);
        g->c[C_AMO] += u - t; g->t = u; if (g->pend) g->pend--; }
    }
  } else if (c == MUL || c == DIV) {
    int n = c == MUL ? 1 : 17;
    for (int k = 0; k < N; k++) { Cfg *g = &cfgs[k]; int m = c == MUL && g->mul1 ? 0 : n; g->t += m; g->c[c == MUL ? C_MUL : C_DIV] += m;
      g->pend = g->pend > n ? g->pend - n : 0; }
  } else if (c == CSR || c == XRET || c == SFENCE || c == WFI) {
    for (int k = 0; k < N; k++) { cfgs[k].t += 1; cfgs[k].c[C_SER]++; if (cfgs[k].pend) cfgs[k].pend--; }
    serial_before = 1;
    if (c == SFENCE) { memset(tlb, 0, sizeof tlb); memset(big, 0, sizeof big); memset(two, 0, sizeof two); }
    if (c == CSR && r->insn >> 20 == 0x180) {
      { memset(tlb, 0, sizeof tlb); memset(big, 0, sizeof big); memset(two, 0, sizeof two); }
      u32 f = r->insn >> 12 & 3, s = r->insn >> 14 & 1 ? r->insn >> 15 & 31 : rs1;
      satp = f == 1 ? s : f == 2 ? satp | s : satp & ~s;
    }
  }
  if (r->rd) x[r->rd] = r->rd_val;
}

static u8 *slurp(const char *p, u32 *n) { FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(2); } fseek(f, 0, 2); *n = ftell(f); rewind(f); u8 *b = n2d_alloc(*n); if (fread(b, 1, *n, f) != *n) exit(2); fclose(f); return b; }
static u64 mtime(void) { return (u64)n2d_mtime_hi() << 32 | n2d_mtime_lo(); }
static char tail[4096]; static int tn; static int echo;
static void uart(void) { u8 b[512]; u32 n; while ((n = n2d_uart_read(b, 512))) { if (echo) fwrite(b, 1, n, stderr); if (tn + n > sizeof tail) tn = 0; memcpy(tail + tn, b, n); tn += n; } }

int main(int argc, char **argv) {
  if (argc < 7) { fputs("usage: cpi-model LIBN2D_EMU.SO ROM DISK|- IMAGE|- SKIP WINDOW [TEXT]\n", stderr); return 2; }
  void *h = dlopen(argv[1], RTLD_NOW); if (!h) { puts(dlerror()); return 2; }
#define G(n) *(void **)&n = dlsym(h, #n);
  G(n2d_init) G(n2d_alloc) G(n2d_load_rom) G(n2d_disk_attach) G(n2d_load_elf) G(n2d_load_ram) G(n2d_run) G(n2d_mtime_lo) G(n2d_mtime_hi) G(n2d_uart_read) G(n2d_uart_write)
  G(n2d_trace_enable) G(n2d_trace_read) G(n2d_reg) G(n2d_csr) G(n2d_mem_read) G(n2d_fb_seq)
  n2d_init(128 << 20, 100000000, 1); u32 n; u8 *b;
  if (strcmp(argv[2], "-")) { b = slurp(argv[2], &n); n2d_load_rom(b, n); }
  if (strcmp(argv[3], "-")) { b = slurp(argv[3], &n); n2d_disk_attach(b, n); }
  if (strcmp(argv[4], "-")) { b = slurp(argv[4], &n); if (n2d_load_elf(b, n)) n2d_load_ram(0x80000000, b, n); }
  u64 skip = strtoull(argv[5], 0, 0), window = strtoull(argv[6], 0, 0);
  echo = getenv("ECHO") != 0;
  if (argc > 7) {                              // wait for the prompt, type, go on for `skip` ticks
    while (!(tn > 1 && tail[tn - 1] == ' ' && memchr(tail, '$', tn)) && mtime() < 2000000000) { if (n2d_run(1000000) > 1) break; uart(); }
    fprintf(stderr, "[prompt at %llu]\n", (unsigned long long)mtime());
    n2d_uart_write((u8 *)argv[7], strlen(argv[7])); n2d_uart_write((u8 *)"\n", 1); skip += mtime();
  }
  while (mtime() < skip) { u64 d = skip - mtime(); u32 st = n2d_run(d > 10000000 ? 10000000 : d); uart(); if (st) { fprintf(stderr, "status %u\n", st); break; } }
  if (getenv("FRAMES")) { u32 f = atoi(getenv("FRAMES")); while (n2d_fb_seq() < f && n2d_run(500000) < 2) uart(); }
  fprintf(stderr, "trace from mtime %llu, frame %u\n", (unsigned long long)mtime(), n2d_fb_seq());
  for (int i = 0; i < 32; i++) x[i] = n2d_reg(i);
  satp = n2d_csr(0x180);
  for (int k = 0; k < N; k++) { memset(cfgs[k].itag, 0, sizeof cfgs[k].itag); memset(cfgs[k].dtag, 0, sizeof cfgs[k].dtag); }
  u64 m0 = mtime(), done = 0; u32 seq = n2d_fb_seq(); static Rec buf[1 << 20];
  n2d_trace_enable(1);
  while (done < window) {
    u32 st = n2d_run(4000), got;
    while ((got = n2d_trace_read(buf, 1 << 20))) for (u32 i = 0; i < got; i++) { one(&buf[i]); done += !buf[i].kind; }
    uart(); if (st) { fprintf(stderr, "status %u\n", st); break; }
  }
  u64 ticks = mtime() - m0, idle = ticks - done; double I = done;
  printf("window: mtime %llu + %llu, %llu instructions, %llu idle ticks, %u frames\n", (unsigned long long)m0, (unsigned long long)ticks, (unsigned long long)done, (unsigned long long)idle, n2d_fb_seq() - seq);
  printf("mix %%:"); for (int i = 0; i < NCLS; i++) printf(" %s %.3f", cname[i], ncls[i] * 100 / I);
  printf("\nper 1000: traps %.4f (irq %.4f, page faults %.4f) dev stores %.3f loads %.3f fb stores %.3f rom fetches %.3f blk %.4f\n", ntrap * 1e3 / I, nirq * 1e3 / I, npf * 1e3 / I, dev_st * 1e3 / I, dev_ld * 1e3 / I, fb_st * 1e3 / I, rom_f * 1e3 / I, blk * 1e3 / I);
  printf("%-28s %6s %10s", "config", "CPI", "cycles"); for (int i = 1; i < NC; i++) printf(" %9s", kname[i]); puts("");
  for (int k = 0; k < N; k++) { Cfg *g = &cfgs[k];
    printf("%-28s %6.3f %10llu", g->name, g->t / I, (unsigned long long)g->t); for (int i = 1; i < NC; i++) printf(" %9.4f", g->c[i] / I);
    if (g->L) printf("  I$ %.2f%% D$ %.2f%% full/kI %.2f confl/kI %.3f merged/kI %.2f", g->im * 100. / g->ir, g->dm * 100. / g->dr, g->fulls * 1e3 / I, g->conflicts * 1e3 / I, g->merged * 1e3 / I);
    if (g->buf0) printf("  absorbed %.2f%% of stores", g->absorbed * 100. / ncls[STORE]);
    puts(""); }
  for (int f = 0; f < 2; f++) { printf("%s TLB misses per 1000 instructions, 16 32 64 128 256 512 entries:", f ? "fetch" : "data"); for (int k = 0; k < 6; k++) printf(" %.3f", bigm[f][k] * 1e3 / I); printf(", 16 x 2 ways: %.3f\n", twom[f] * 1e3 / I); }
  return 0;
}
