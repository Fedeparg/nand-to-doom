/* Section placement and relocation. */
#include "nld.h"

static uint32_t align_up(uint32_t v, uint32_t a)
{
    return (v + a - 1) & ~(a - 1);
}

static int insec_cmp(const void *a, const void *b)
{
    const struct insec *x = *(struct insec *const *)a, *y = *(struct insec *const *)b;
    if (x->out != y->out)
        return x->out < y->out ? -1 : 1;
    if (x->group != y->group)
        return x->group < y->group ? -1 : 1;
    if (x->priority != y->priority)
        return x->priority < y->priority ? -1 : 1;
    return x->order < y->order ? -1 : x->order > y->order;
}

uint32_t symbol_address(const struct global *g)
{
    if (g->linker)
        return g->value;
    switch (g->state) {
    case G_COMMON:
        return g->value;
    case G_DEF:
    case G_DEF_WEAK:
        if (g->shndx == SHN_ABS)
            return g->value;
        return g->obj->sec[g->shndx].addr + g->value;
    default:
        return 0;
    }
}

/* Define a linker-provided symbol, unless the program already has one. */
static void provide(const char *name, uint32_t value, int section)
{
    struct global *g = global_get(name);
    if (g->state != G_UNDEF && g->state != G_UNDEF_WEAK)
        return;
    g->linker = 1;
    g->state = G_DEF;
    g->value = value;
    g->section = section;
}

static void array_bounds(const struct layout *l, int group, const char *start, const char *end)
{
    uint32_t i, lo = l->addr[OUT_DATA], hi = lo;
    int found = 0;
    for (i = 0; i < l->norder; i++) {
        const struct insec *s = l->order[i];
        if (s->out != OUT_DATA || s->group != group)
            continue;
        if (!found++)
            lo = s->addr;
        hi = s->addr + s->size;
    }
    if (!found)
        hi = lo;
    provide(start, lo, OUT_DATA);
    provide(end, hi, OUT_DATA);
}

void do_layout(struct layout *l, uint32_t text_addr)
{
    uint32_t i, addr = text_addr, n = 0, cap = 0;
    int k, out;

    for (k = 0; k < nobjects; k++)
        for (i = 0; i < objects[k]->nsec; i++) {
            struct insec *s = &objects[k]->sec[i];
            if (s->out == OUT_NONE)
                continue;
            VEC_PUSH(l->order, n, cap);
            l->order[n++] = s;
        }
    l->norder = n;
    if (n)
        qsort(l->order, n, sizeof *l->order, insec_cmp);

    for (out = 0; out < OUT_COUNT; out++)
        l->align[out] = 4;
    for (i = 0; i < n; i++)
        if (l->order[i]->align > l->align[l->order[i]->out])
            l->align[l->order[i]->out] = l->order[i]->align;

    i = 0;
    for (out = 0; out < OUT_COUNT; out++) {
        uint32_t a = l->align[out];
        /* Code, read-only data and writable data each start a new page. */
        if (out == OUT_RODATA || out == OUT_DATA)
            a = PAGE;
        if (out != OUT_TEXT) {
            uint32_t start = align_up(addr, a);
            if (start < addr)
                fatal("%s: does not fit in the address space", "program");
            addr = start;
        }
        l->addr[out] = addr;
        for (; i < n && l->order[i]->out == out; i++) {
            struct insec *s = l->order[i];
            uint32_t at = align_up(addr, s->align);
            if (at < addr || at + s->size < at)
                fatal("%s: program does not fit in the address space", s->obj->name);
            s->addr = at;
            addr = at + s->size;
        }
        if (out == OUT_BSS) {
            int g;
            for (g = 0; g < nglobals; g++) {
                struct global *s = globals[g];
                uint32_t al;
                if (s->state != G_COMMON)
                    continue;
                al = s->align ? s->align : 1;
                if ((al & (al - 1)) || al > PAGE)
                    fatal("%s: bad common alignment", s->name);
                if (al > l->align[out])
                    l->align[out] = al;
                s->value = align_up(addr, al);
                s->section = OUT_BSS;
                if (s->value < addr || s->value + s->size < s->value)
                    fatal("%s: program does not fit in the address space", s->name);
                addr = s->value + s->size;
            }
        }
        l->size[out] = addr - l->addr[out];
    }

    provide("__text_start", l->addr[OUT_TEXT], OUT_TEXT);
    provide("_etext", l->addr[OUT_TEXT] + l->size[OUT_TEXT], OUT_TEXT);
    provide("__rodata_start", l->addr[OUT_RODATA], OUT_RODATA);
    provide("__data_start", l->addr[OUT_DATA], OUT_DATA);
    provide("_edata", l->addr[OUT_DATA] + l->size[OUT_DATA], OUT_DATA);
    provide("__bss_start", l->addr[OUT_BSS], OUT_BSS);
    provide("_end", l->addr[OUT_BSS] + l->size[OUT_BSS], OUT_BSS);
    provide("__global_pointer$", 0, OUT_NONE);
    array_bounds(l, 1, "__preinit_array_start", "__preinit_array_end");
    array_bounds(l, 2, "__init_array_start", "__init_array_end");
    array_bounds(l, 3, "__fini_array_start", "__fini_array_end");
}

/* ---- relocation ---- */

static void where(const struct insec *s, uint32_t off, const char *what, const char *sym)
{
    fprintf(stderr, "nld: error: %s:(%s+0x%lx): %s", s->obj->name, s->name, (unsigned long)off,
            what);
    if (sym && *sym)
        fprintf(stderr, " `%s'", sym);
    fputc('\n', stderr);
    nerrors++;
}

/* Address of the symbol a relocation refers to; 0 if it cannot be resolved. */
static int target(const struct insec *s, const struct rela *r, uint32_t *value,
                  const char **name)
{
    const struct esym *y = &s->obj->sym[r->sym];
    *value = 0;
    *name = "";
    if (!r->sym)
        return 1;
    *name = y->name;
    if (y->g) {
        if (y->g->state == G_UNDEF) {
            if (!y->g->reported) {
                where(s, r->off, "undefined reference to", y->g->name);
                y->g->reported = 1;
            }
            return 0;
        }
        *value = symbol_address(y->g);
        return 1;
    }
    if (y->shndx == SHN_ABS) {
        *value = y->value;
        return 1;
    }
    if (y->shndx == SHN_UNDEF || y->shndx == SHN_COMMON ||
        s->obj->sec[y->shndx].out == OUT_NONE) {
        where(s, r->off, "reference to a discarded or missing local symbol", y->name);
        return 0;
    }
    *value = s->obj->sec[y->shndx].addr + y->value;
    return 1;
}

static void patch(unsigned char *p, uint32_t mask, uint32_t bits)
{
    put32(p, (get32(p) & ~mask) | bits);
}

/* The value of the %pcrel_hi that a %pcrel_lo relocation points to. The label
 * may be global; an addend, as in %pcrel_lo(label+4), moves the target and not
 * the place of the auipc. */
static int paired_hi(const struct insec *s, const struct rela *r, uint32_t *value)
{
    const struct esym *y = &s->obj->sym[r->sym];
    const struct insec *hs;
    const struct object *o = s->obj;
    uint32_t lo = 0, hi, addr, shndx = y->shndx, value_at = y->value;
    const char *name;

    if (y->g) {
        o = y->g->obj;
        shndx = y->g->state == G_DEF || y->g->state == G_DEF_WEAK ? y->g->shndx : SHN_UNDEF;
        value_at = y->g->value;
    }
    if (!r->sym || !shndx || !o || shndx >= o->nsec || o->sec[shndx].out == OUT_NONE) {
        where(s, r->off, "%pcrel_lo does not point to a label", y->name);
        return 0;
    }
    hs = &o->sec[shndx];
    hi = hs->nrel;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (hs->rel[mid].off < value_at)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (; lo < hs->nrel && hs->rel[lo].off == value_at; lo++)
        if (hs->rel[lo].type == R_RISCV_PCREL_HI20) {
            if (!target(hs, &hs->rel[lo], &addr, &name))
                return 0;
            *value = addr + hs->rel[lo].addend - (hs->addr + value_at);
            if (hi20(*value) != hi20(*value + r->addend)) {
                where(s, r->off, "%pcrel_lo addend does not fit the %pcrel_hi of", y->name);
                return 0;
            }
            *value += r->addend;
            return 1;
        }
    where(s, r->off, "%pcrel_lo without a matching %pcrel_hi", y->name);
    return 0;
}

static void apply(const struct insec *s, const struct rela *r, unsigned char *image)
{
    uint32_t sym, v, place = s->addr + r->off, width = 4;
    unsigned char *p;
    const char *name;

    switch (r->type) {
    case R_RISCV_NONE:
    case R_RISCV_RELAX:
    case R_RISCV_ALIGN:
        return;
    case R_RISCV_ADD8: case R_RISCV_SUB8: case R_RISCV_SUB6: case R_RISCV_SET6:
    case R_RISCV_SET8:
        width = 1;
        break;
    case R_RISCV_ADD16: case R_RISCV_SUB16: case R_RISCV_SET16:
        width = 2;
        break;
    case R_RISCV_CALL: case R_RISCV_CALL_PLT:
        width = 8;
        break;
    default:
        break;
    }
    if (r->off > s->size || width > s->size - r->off) {
        where(s, r->off, "relocation outside its section", 0);
        return;
    }
    p = image + r->off;
    if (r->type == R_RISCV_PCREL_LO12_I || r->type == R_RISCV_PCREL_LO12_S) {
        if (!paired_hi(s, r, &v))
            return;
        if (r->type == R_RISCV_PCREL_LO12_I)
            patch(p, 0xfff00000u, enc_i(v));
        else
            patch(p, 0xfe000f80u, enc_s(v));
        return;
    }
    if (!target(s, r, &sym, &name))
        return;
    v = sym + r->addend;

    switch (r->type) {
    case R_RISCV_32:
    case R_RISCV_SET32:
        put32(p, v);
        break;
    case R_RISCV_32_PCREL:
        put32(p, v - place);
        break;
    case R_RISCV_BRANCH:
        v -= place;
        if (v + 0x1000u >= 0x2000u || (v & 1))
            where(s, r->off, "branch out of range to", name);
        patch(p, 0xfe000f80u, enc_b(v));
        break;
    case R_RISCV_JAL:
        v -= place;
        if (v + 0x100000u >= 0x200000u || (v & 1))
            where(s, r->off, "jump out of range to", name);
        patch(p, 0xfffff000u, enc_j(v));
        break;
    case R_RISCV_CALL:
    case R_RISCV_CALL_PLT:
        v -= place;
        patch(p, 0xfffff000u, hi20(v));
        patch(p + 4, 0xfff00000u, enc_i(v));
        break;
    case R_RISCV_PCREL_HI20:
        patch(p, 0xfffff000u, hi20(v - place));
        break;
    case R_RISCV_HI20:
        patch(p, 0xfffff000u, hi20(v));
        break;
    case R_RISCV_LO12_I:
        patch(p, 0xfff00000u, enc_i(v));
        break;
    case R_RISCV_LO12_S:
        patch(p, 0xfe000f80u, enc_s(v));
        break;
    case R_RISCV_ADD8:
        p[0] = (unsigned char)(p[0] + v);
        break;
    case R_RISCV_ADD16:
        put16(p, get16(p) + v);
        break;
    case R_RISCV_ADD32:
        put32(p, get32(p) + v);
        break;
    case R_RISCV_SUB8:
        p[0] = (unsigned char)(p[0] - v);
        break;
    case R_RISCV_SUB16:
        put16(p, get16(p) - v);
        break;
    case R_RISCV_SUB32:
        put32(p, get32(p) - v);
        break;
    case R_RISCV_SUB6:
        p[0] = (unsigned char)((p[0] & 0xc0) | ((p[0] - v) & 0x3f));
        break;
    case R_RISCV_SET6:
        p[0] = (unsigned char)((p[0] & 0xc0) | (v & 0x3f));
        break;
    case R_RISCV_SET8:
        p[0] = (unsigned char)v;
        break;
    case R_RISCV_SET16:
        put16(p, v);
        break;
    default:
        where(s, r->off, "unsupported relocation type against", name);
        break;
    }
}

/* Copy the input sections into the output images and relocate them. */
void relocate(const struct layout *l, unsigned char **images)
{
    uint32_t i, k;
    for (i = 0; i < l->norder; i++) {
        const struct insec *s = l->order[i];
        unsigned char *image;
        if (s->out == OUT_BSS || !s->size)
            continue;
        image = images[s->out] + (s->addr - l->addr[s->out]);
        memcpy(image, s->obj->data + s->off, s->size);
        for (k = 0; k < s->nrel; k++)
            apply(s, &s->rel[k], image);
    }
}
