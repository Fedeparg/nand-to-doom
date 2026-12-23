/* ELF32 little-endian RISC-V constants and byte-level access, shared by nas, ndis, nld and nar. */
#ifndef N2D_BINUTILS_ELF_H
#define N2D_BINUTILS_ELF_H

#include <stdint.h>

#define EHDR_SIZE 52u
#define PHDR_SIZE 32u
#define SHDR_SIZE 40u
#define SYM_SIZE 16u
#define RELA_SIZE 12u

#define ET_REL 1
#define ET_EXEC 2
#define EM_RISCV 243
#define PT_LOAD 1u

#define SHT_NULL 0u
#define SHT_PROGBITS 1u
#define SHT_SYMTAB 2u
#define SHT_STRTAB 3u
#define SHT_RELA 4u
#define SHT_NOTE 7u
#define SHT_NOBITS 8u
#define SHT_REL 9u
#define SHT_INIT_ARRAY 14u
#define SHT_FINI_ARRAY 15u
#define SHT_PREINIT_ARRAY 16u
#define SHT_RISCV_ATTRIBUTES 0x70000003u

#define SHF_WRITE 1u
#define SHF_ALLOC 2u
#define SHF_EXECINSTR 4u
#define SHF_MERGE 0x10u
#define SHF_STRINGS 0x20u
#define SHF_INFO_LINK 0x40u
#define SHF_TLS 0x400u

#define SHN_UNDEF 0u
#define SHN_LORESERVE 0xff00u
#define SHN_ABS 0xfff1u
#define SHN_COMMON 0xfff2u

#define STB_LOCAL 0
#define STB_GLOBAL 1
#define STB_WEAK 2
#define STT_NOTYPE 0
#define STT_OBJECT 1
#define STT_FUNC 2
#define STT_SECTION 3
#define STT_FILE 4

#define R_RISCV_NONE 0
#define R_RISCV_32 1
#define R_RISCV_BRANCH 16
#define R_RISCV_JAL 17
#define R_RISCV_CALL 18
#define R_RISCV_CALL_PLT 19
#define R_RISCV_PCREL_HI20 23
#define R_RISCV_PCREL_LO12_I 24
#define R_RISCV_PCREL_LO12_S 25
#define R_RISCV_HI20 26
#define R_RISCV_LO12_I 27
#define R_RISCV_LO12_S 28
#define R_RISCV_ADD8 33
#define R_RISCV_ADD16 34
#define R_RISCV_ADD32 35
#define R_RISCV_SUB8 37
#define R_RISCV_SUB16 38
#define R_RISCV_SUB32 39
#define R_RISCV_ALIGN 43
#define R_RISCV_RELAX 51
#define R_RISCV_SUB6 52
#define R_RISCV_SET6 53
#define R_RISCV_SET8 54
#define R_RISCV_SET16 55
#define R_RISCV_SET32 56
#define R_RISCV_32_PCREL 57

static inline uint32_t get16(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static inline uint32_t get32(const unsigned char *p)
{
    return get16(p) | (get16(p + 2) << 16);
}

static inline void put16(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v & 0xffu);
    p[1] = (unsigned char)((v >> 8) & 0xffu);
}

static inline void put32(unsigned char *p, uint32_t v)
{
    put16(p, v & 0xffffu);
    put16(p + 2, v >> 16);
}

/* Immediate field encoders: each returns the instruction bits for value v. */
static inline uint32_t enc_i(uint32_t v)
{
    return (v & 0xfffu) << 20;
}

static inline uint32_t enc_s(uint32_t v)
{
    return (((v >> 5) & 0x7fu) << 25) | ((v & 0x1fu) << 7);
}

static inline uint32_t enc_b(uint32_t v)
{
    return (((v >> 12) & 1u) << 31) | (((v >> 5) & 0x3fu) << 25) |
           (((v >> 1) & 0xfu) << 8) | (((v >> 11) & 1u) << 7);
}

static inline uint32_t enc_j(uint32_t v)
{
    return (((v >> 20) & 1u) << 31) | (((v >> 1) & 0x3ffu) << 21) |
           (((v >> 11) & 1u) << 20) | (v & 0xff000u);
}

/* Upper 20 bits, rounded so that adding the sign-extended low 12 bits gives v. */
static inline uint32_t hi20(uint32_t v)
{
    return (v + 0x800u) & 0xfffff000u;
}

#endif
