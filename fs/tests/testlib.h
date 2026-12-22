/* Shared by the n2fs tests: RNG, RAM block device with write recording. Host only. */
#ifndef TESTLIB_H
#define TESTLIB_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../n2fs.h"
#include <n2d/abi.h>

#define DIE(...) do { fprintf(stderr, "%s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); on_die(); exit(1); } while (0)
#define CHECK(c) do { if (!(c)) DIE("check failed: %s", #c); } while (0)
#define CHECK_EQ(a, b) do { long long a_ = (a), b_ = (b); \
    if (a_ != b_) DIE("%s = %lld, expected %s = %lld", #a, a_, #b, b_); } while (0)

extern char die_context[256];      /* printed on failure: how to reproduce */
void on_die(void);

struct rng { uint64_t s; };
uint32_t rnd(struct rng *r);
uint32_t below(struct rng *r, uint32_t n);

/* One entry per sector written, or a flush. */
struct wrec {
    uint32_t sector;               /* FLUSH_MARK for a flush */
    uint8_t data[512];
};
#define FLUSH_MARK 0xFFFFFFFFu

struct ramdev {
    uint8_t *mem;
    uint32_t sectors;
    int recording;
    struct wrec *log;
    size_t nlog, caplog;
    /* undo: remember what every write replaced */
    int undoing;
    struct wrec *undo;
    size_t nundo, capundo;
    /* fault injection: fail the n-th access from now (0 = never) */
    long fail_read, fail_write, fail_flush;
    int64_t clock;
    long allocs;                   /* live allocations */
    unsigned long reads, writes, flushes;
};

void ram_init(struct ramdev *d, uint32_t sectors);
void ram_free(struct ramdev *d);
void ram_port(struct ramdev *d, struct n2fs_port *port);
void ram_poke(struct ramdev *d, uint32_t sector, const uint8_t *data);  /* with undo, not recorded */
void ram_undo(struct ramdev *d, size_t mark);  /* roll back to when nundo was `mark` */

/* n2fs_check that prints the problems; returns their number. */
int check_image(struct ramdev *d, int quiet, struct n2fs_check_result *res);

#endif
