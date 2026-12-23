#include <string.h>

#include "isa.h"

const struct insn insns[] = {
    {"lui", F_U, 0x00000037}, {"auipc", F_U, 0x00000017},
    {"jal", F_JAL, 0x0000006f}, {"jalr", F_JALR, 0x00000067},
    {"beq", F_BRANCH, 0x00000063}, {"bne", F_BRANCH, 0x00001063},
    {"blt", F_BRANCH, 0x00004063}, {"bge", F_BRANCH, 0x00005063},
    {"bltu", F_BRANCH, 0x00006063}, {"bgeu", F_BRANCH, 0x00007063},
    {"lb", F_LOAD, 0x00000003}, {"lh", F_LOAD, 0x00001003}, {"lw", F_LOAD, 0x00002003},
    {"lbu", F_LOAD, 0x00004003}, {"lhu", F_LOAD, 0x00005003},
    {"sb", F_STORE, 0x00000023}, {"sh", F_STORE, 0x00001023}, {"sw", F_STORE, 0x00002023},
    {"addi", F_I, 0x00000013}, {"slti", F_I, 0x00002013}, {"sltiu", F_I, 0x00003013},
    {"xori", F_I, 0x00004013}, {"ori", F_I, 0x00006013}, {"andi", F_I, 0x00007013},
    {"slli", F_SHIFT, 0x00001013}, {"srli", F_SHIFT, 0x00005013}, {"srai", F_SHIFT, 0x40005013},
    {"add", F_R, 0x00000033}, {"sub", F_R, 0x40000033}, {"sll", F_R, 0x00001033},
    {"slt", F_R, 0x00002033}, {"sltu", F_R, 0x00003033}, {"xor", F_R, 0x00004033},
    {"srl", F_R, 0x00005033}, {"sra", F_R, 0x40005033}, {"or", F_R, 0x00006033},
    {"and", F_R, 0x00007033},
    {"mul", F_R, 0x02000033}, {"mulh", F_R, 0x02001033}, {"mulhsu", F_R, 0x02002033},
    {"mulhu", F_R, 0x02003033}, {"div", F_R, 0x02004033}, {"divu", F_R, 0x02005033},
    {"rem", F_R, 0x02006033}, {"remu", F_R, 0x02007033},
    {"lr.w", F_LR, 0x1000202f}, {"sc.w", F_AMO, 0x1800202f},
    {"amoswap.w", F_AMO, 0x0800202f}, {"amoadd.w", F_AMO, 0x0000202f},
    {"amoxor.w", F_AMO, 0x2000202f}, {"amoand.w", F_AMO, 0x6000202f},
    {"amoor.w", F_AMO, 0x4000202f}, {"amomin.w", F_AMO, 0x8000202f},
    {"amomax.w", F_AMO, 0xa000202f}, {"amominu.w", F_AMO, 0xc000202f},
    {"amomaxu.w", F_AMO, 0xe000202f},
    {"csrrw", F_CSR, 0x00001073}, {"csrrs", F_CSR, 0x00002073}, {"csrrc", F_CSR, 0x00003073},
    {"csrrwi", F_CSRI, 0x00005073}, {"csrrsi", F_CSRI, 0x00006073},
    {"csrrci", F_CSRI, 0x00007073},
    {"ecall", F_NONE, 0x00000073}, {"ebreak", F_NONE, 0x00100073},
    {"sret", F_NONE, 0x10200073}, {"mret", F_NONE, 0x30200073},
    {"wfi", F_NONE, 0x10500073}, {"fence.i", F_NONE, 0x0000100f},
    {"fence.tso", F_NONE, 0x8330000f}, {"unimp", F_NONE, 0xc0001073},
    {"fence", F_FENCE, 0x0000000f}, {"sfence.vma", F_SFENCE, 0x12000073},
};

const int ninsns = (int)(sizeof insns / sizeof insns[0]);

const struct insn *find_insn(const char *name)
{
    int i;
    for (i = 0; i < ninsns; i++)
        if (!strcmp(insns[i].name, name))
            return &insns[i];
    return 0;
}

const char *const reg_names[32] = {
    "zero", "ra", "sp", "gp", "tp", "t0", "t1", "t2", "s0", "s1", "a0", "a1", "a2", "a3",
    "a4", "a5", "a6", "a7", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "s10", "s11",
    "t3", "t4", "t5", "t6",
};

int find_reg(const char *name)
{
    int i;
    if (name[0] == 'x' && name[1] >= '0' && name[1] <= '9') {
        int n = name[1] - '0';
        const char *p = name + 2;
        if (*p >= '0' && *p <= '9' && n)
            n = n * 10 + (*p++ - '0');
        return !*p && n < 32 ? n : -1;
    }
    for (i = 0; i < 32; i++)
        if (!strcmp(reg_names[i], name))
            return i;
    return strcmp(name, "fp") ? -1 : 8;
}

struct csr {
    const char *name;
    uint32_t num;
};

static const struct csr csrs[] = {
    {"fflags", 0x001}, {"frm", 0x002}, {"fcsr", 0x003},
    {"sstatus", 0x100}, {"sie", 0x104}, {"stvec", 0x105}, {"scounteren", 0x106},
    {"senvcfg", 0x10a}, {"sscratch", 0x140}, {"sepc", 0x141}, {"scause", 0x142},
    {"stval", 0x143}, {"sip", 0x144}, {"stimecmp", 0x14d}, {"stimecmph", 0x15d},
    {"satp", 0x180},
    {"mstatus", 0x300}, {"misa", 0x301}, {"medeleg", 0x302}, {"mideleg", 0x303},
    {"mie", 0x304}, {"mtvec", 0x305}, {"mcounteren", 0x306}, {"menvcfg", 0x30a},
    {"mstatush", 0x310}, {"menvcfgh", 0x31a}, {"mcountinhibit", 0x320},
    {"mscratch", 0x340}, {"mepc", 0x341}, {"mcause", 0x342}, {"mtval", 0x343}, {"mip", 0x344},
    {"pmpcfg0", 0x3a0}, {"pmpcfg1", 0x3a1}, {"pmpcfg2", 0x3a2}, {"pmpcfg3", 0x3a3},
    {"pmpaddr0", 0x3b0}, {"pmpaddr1", 0x3b1}, {"pmpaddr2", 0x3b2}, {"pmpaddr3", 0x3b3},
    {"pmpaddr4", 0x3b4}, {"pmpaddr5", 0x3b5}, {"pmpaddr6", 0x3b6}, {"pmpaddr7", 0x3b7},
    {"mcycle", 0xb00}, {"minstret", 0xb02}, {"mcycleh", 0xb80}, {"minstreth", 0xb82},
    {"cycle", 0xc00}, {"time", 0xc01}, {"instret", 0xc02},
    {"cycleh", 0xc80}, {"timeh", 0xc81}, {"instreth", 0xc82},
    {"mvendorid", 0xf11}, {"marchid", 0xf12}, {"mimpid", 0xf13}, {"mhartid", 0xf14},
    {"mconfigptr", 0xf15},
};

int find_csr(const char *name)
{
    int i;
    for (i = 0; i < (int)(sizeof csrs / sizeof csrs[0]); i++)
        if (!strcmp(csrs[i].name, name))
            return (int)csrs[i].num;
    return -1;
}

const char *csr_name(uint32_t num)
{
    int i;
    for (i = 0; i < (int)(sizeof csrs / sizeof csrs[0]); i++)
        if (csrs[i].num == num)
            return csrs[i].name;
    return 0;
}
