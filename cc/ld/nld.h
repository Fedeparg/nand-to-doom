/* nld internals. */
#ifndef N2D_NLD_H
#define N2D_NLD_H

#include <stdarg.h>

#include "../as/util.h"

#define PAGE 0x1000u
#define DEFAULT_TEXT 0x10000u

/* Output sections, in their fixed order. */
enum out { OUT_TEXT, OUT_RODATA, OUT_DATA, OUT_BSS, OUT_COUNT, OUT_NONE = OUT_COUNT };

struct object;

struct rela {
    uint32_t off, type, sym, addend;
};

struct insec {
    struct object *obj;
    const char *name;
    uint32_t type, flags, off, size, align;
    int out;                /* enum out */
    int group;              /* ordering inside the output section */
    uint32_t priority;      /* init/fini array priority */
    uint32_t order;         /* input order */
    uint32_t addr;
    struct rela *rel;       /* sorted by offset */
    uint32_t nrel;
};

struct esym {
    const char *name;
    uint32_t value, size, shndx;
    int bind, type;
    struct global *g;       /* NULL for locals */
};

struct object {
    const char *name;       /* "file.o" or "lib.a(file.o)" */
    const unsigned char *data;
    uint32_t size;
    struct insec *sec;      /* indexed like the section headers */
    uint32_t nsec;
    struct esym *sym;
    uint32_t nsym;
};

enum state { G_NEW, G_UNDEF_WEAK, G_UNDEF, G_COMMON, G_DEF_WEAK, G_DEF };

struct global {
    const char *name;
    struct global *next;    /* hash chain */
    int state;
    struct object *obj;     /* definer */
    struct object *ref;     /* first referrer */
    uint32_t shndx, value, size, align;
    int type;
    int linker;             /* defined by the linker */
    int section;            /* output section of a linker symbol, or OUT_NONE */
    int reported;
};

extern struct object **objects;
extern int nobjects;
extern struct global **globals;
extern int nglobals;
extern int nerrors;

/* Report an error; up to two string arguments. */
void err(const char *fmt, const char *a, const char *b);
void fatal(const char *fmt, const char *a);

struct global *global_get(const char *name);
void add_object(const char *name, const unsigned char *data, uint32_t size);
int add_archive(const char *path, const unsigned char *data, uint32_t size);

struct layout {
    uint32_t addr[OUT_COUNT], size[OUT_COUNT], align[OUT_COUNT];
    struct insec **order;
    uint32_t norder;
};

void do_layout(struct layout *l, uint32_t text_addr);
uint32_t symbol_address(const struct global *g);
void relocate(const struct layout *l, unsigned char **images);

#endif
