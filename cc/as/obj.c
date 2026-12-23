/* ELF32 relocatable object writer. */
#include "nas.h"

static int is_global(const struct sym *s)
{
    return s->bind == STB_GLOBAL || s->bind == STB_WEAK ||
           (s->bind == BIND_UNSET && s->sec == SEC_UNDEF) || s->sec == SEC_COMMON;
}

static int wanted(const struct sym *s)
{
    if (s->sec == SEC_UNDEF)
        return s->used || s->bind == STB_GLOBAL || s->bind == STB_WEAK;
    if (s->local_label)
        return s->used;
    return 1;
}

static uint32_t shndx_of(const struct sym *s)
{
    if (s->sec == SEC_UNDEF)
        return SHN_UNDEF;
    if (s->sec == SEC_ABS)
        return SHN_ABS;
    if (s->sec == SEC_COMMON)
        return SHN_COMMON;
    return (uint32_t)s->sec + 1;
}

/* "A", length, vendor, Tag_File, length, Tag_RISCV_arch, string. */
static void attributes(struct buf *b)
{
    static const char arch[] = "rv32i2p1_m2p0_a2p1_zicsr2p0_zifencei2p0";
    uint32_t sub = 1 + 4 + 1 + (uint32_t)sizeof arch;
    buf_byte(b, 'A');
    buf_u32(b, 4 + 6 + sub);
    buf_add(b, "riscv", 6);
    buf_byte(b, 1);
    buf_u32(b, sub);
    buf_byte(b, 5);
    buf_add(b, arch, (uint32_t)sizeof arch);
}

static void symbol_name(struct buf *strtab, const struct sym *s, uint32_t *off)
{
    if (strchr(s->name, '\001'))
        *off = buf_str(strtab, ".L0 ");   /* internal labels are anonymous */
    else
        *off = buf_str(strtab, s->name);
}

int write_object(const char *path, struct section **secs, int nsecs, struct sym **syms,
                 int nsyms, const char *source_name)
{
    struct buf out = {0, 0, 0}, shdrs = {0, 0, 0}, shstr = {0, 0, 0};
    struct buf symtab = {0, 0, 0}, strtab = {0, 0, 0}, attr = {0, 0, 0};
    uint32_t nsym = 1, nlocal, shnum, symtab_index, i32;
    uint32_t *secoff;
    int i, k, nrela = 0, pass_no, ok;

    buf_add(&out, 0, EHDR_SIZE);
    buf_shdr(&shdrs, 0, SHT_NULL, 0, 0, 0, 0, 0, 0, 0, 0);
    buf_str(&shstr, "");
    buf_str(&strtab, "");

    buf_sym(&symtab, 0, 0, 0, 0, 0, 0, 0);
    if (source_name) {
        buf_sym(&symtab, buf_str(&strtab, source_name), 0, 0, STB_LOCAL, STT_FILE, 0, SHN_ABS);
        nsym++;
    }
    nlocal = 0;
    for (pass_no = 0; pass_no < 2; pass_no++) {
        for (i = 0; i < nsyms; i++) {
            struct sym *s = syms[i];
            uint32_t name;
            int bind;
            if (!wanted(s) || is_global(s) != pass_no)
                continue;
            bind = !pass_no ? STB_LOCAL : s->bind == STB_WEAK ? STB_WEAK : STB_GLOBAL;
            if (s->sec == SEC_UNDEF && s->local_label) {
                fprintf(stderr, "nas: error: undefined local label %s\n", s->name);
                return 0;
            }
            symbol_name(&strtab, s, &name);
            s->outidx = nsym++;
            buf_sym(&symtab, name, s->sec == SEC_UNDEF ? 0 : s->value,
                    s->sec == SEC_UNDEF ? 0 : s->size, bind, s->type, s->other, shndx_of(s));
        }
        if (!pass_no)
            nlocal = nsym;
    }

    /* User sections are numbered 1..nsecs in order. */
    secoff = xmalloc((size_t)nsecs * sizeof *secoff);
    for (i = 0; i < nsecs; i++) {
        struct section *s = secs[i];
        buf_align(&out, s->align > 16 ? 16 : s->align);
        secoff[i] = out.len;
        if (s->type != SHT_NOBITS && s->data.len)
            buf_add(&out, s->data.p, s->data.len);
        buf_shdr(&shdrs, buf_str(&shstr, s->name), s->type, s->flags, 0, secoff[i], s->size,
                 0, 0, s->align, s->entsize);
        if (s->nrel)
            nrela++;
    }
    free(secoff);
    shnum = 1u + (uint32_t)nsecs;
    symtab_index = shnum + (uint32_t)nrela + 1;
    for (i = 0; i < nsecs; i++) {
        struct section *s = secs[i];
        char *name;
        if (!s->nrel)
            continue;
        buf_align(&out, 4);
        i32 = out.len;
        for (k = 0; k < s->nrel; k++) {
            buf_u32(&out, s->rel[k].off);
            buf_u32(&out, (s->rel[k].sym->outidx << 8) | (uint32_t)s->rel[k].type);
            buf_u32(&out, s->rel[k].addend);
        }
        name = xmalloc(strlen(s->name) + 6);
        sprintf(name, ".rela%s", s->name);
        buf_shdr(&shdrs, buf_str(&shstr, name), SHT_RELA, SHF_INFO_LINK, 0, i32,
                 (uint32_t)s->nrel * RELA_SIZE, symtab_index, (uint32_t)i + 1, 4, RELA_SIZE);
        free(name);
        shnum++;
    }

    attributes(&attr);
    buf_shdr(&shdrs, buf_str(&shstr, ".riscv.attributes"), SHT_RISCV_ATTRIBUTES, 0, 0, out.len,
             attr.len, 0, 0, 1, 0);
    buf_add(&out, attr.p, attr.len);
    shnum++;

    buf_align(&out, 4);
    buf_shdr(&shdrs, buf_str(&shstr, ".symtab"), SHT_SYMTAB, 0, 0, out.len, symtab.len,
             shnum + 1, nlocal, 4, SYM_SIZE);
    buf_add(&out, symtab.p, symtab.len);
    shnum++;
    buf_shdr(&shdrs, buf_str(&shstr, ".strtab"), SHT_STRTAB, 0, 0, out.len, strtab.len,
             0, 0, 1, 0);
    buf_add(&out, strtab.p, strtab.len);
    shnum++;
    i32 = buf_str(&shstr, ".shstrtab");
    buf_shdr(&shdrs, i32, SHT_STRTAB, 0, 0, out.len, shstr.len, 0, 0, 1, 0);
    buf_add(&out, shstr.p, shstr.len);
    shnum++;

    buf_align(&out, 4);
    memcpy(out.p, "\177ELF\001\001\001", 7);
    put16(out.p + 16, ET_REL);
    put16(out.p + 18, EM_RISCV);
    put32(out.p + 20, 1);
    put32(out.p + 32, out.len);
    put16(out.p + 40, EHDR_SIZE);
    put16(out.p + 46, SHDR_SIZE);
    put16(out.p + 48, shnum);
    put16(out.p + 50, shnum - 1);
    buf_add(&out, shdrs.p, shdrs.len);

    ok = write_file(path, out.p, out.len);
    free(out.p);
    free(shdrs.p);
    free(shstr.p);
    free(symtab.p);
    free(strtab.p);
    free(attr.p);
    return ok;
}
