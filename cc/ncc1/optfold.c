/* Constant folding on IR operations, with the results of the target's instructions and
 * runtime library (SOFTWARE.md section 2): wrap-around, RV32M division, saturating
 * conversions, canonical NaNs. */
#include "opt.h"

static uint64_t mask_of(int ty)
{
    return ty == IT_I32 || ty == IT_F32 ? 0xffffffffu : ~(uint64_t)0;
}

static uint64_t sign_extend(uint64_t v, int bits)
{
    uint64_t s = (uint64_t)1 << (bits - 1);

    if (bits < 64)
        v &= ((uint64_t)1 << bits) - 1;
    return (v ^ s) - s;
}

static uint64_t divide(int op, uint64_t a, uint64_t b)  /* sign- or zero-extended operands */
{
    int is_signed = op == IR_DIVS || op == IR_REMS, na = 0, nb = 0;
    uint64_t r;

    if (b == 0)
        return op == IR_DIVS || op == IR_DIVU ? ~(uint64_t)0 : a;
    if (is_signed) {
        na = (int)(a >> 63);
        nb = (int)(b >> 63);
        a = na ? 0 - a : a;
        b = nb ? 0 - b : b;
    }
    if (op == IR_DIVS || op == IR_DIVU) {
        r = a / b;
        return na ^ nb ? 0 - r : r;
    }
    r = a % b;
    return na ? 0 - r : r;
}

/* Integer operation op of type ty (comparisons: of operands of type ty). Returns 0 if
 * the result is undefined (shift counts). */
int fold_int(int op, int ty, uint64_t a, uint64_t b, uint64_t *r)
{
    int bits = ty == IT_I32 ? 32 : 64;
    uint64_t sa = sign_extend(a, bits), sb = sign_extend(b, bits), top = (uint64_t)1 << 63;

    a &= mask_of(ty);
    switch (op) {
    case IR_SHL: case IR_SHRS: case IR_SHRU:
        b &= 0xffffffffu;
        if (b >= (uint64_t)bits)
            return 0;
        break;
    default:
        b &= mask_of(ty);
        break;
    }
    switch (op) {
    case IR_COPY: *r = a; break;
    case IR_ADD: *r = a + b; break;
    case IR_SUB: *r = a - b; break;
    case IR_MUL: *r = a * b; break;
    case IR_MULHU: *r = a * b >> 32; break;
    case IR_MULHS: *r = sa * sb >> 32; break;
    case IR_DIVS: case IR_REMS: *r = divide(op, sa, sb); break;
    case IR_DIVU: case IR_REMU: *r = divide(op, a, b); break;
    case IR_AND: *r = a & b; break;
    case IR_OR: *r = a | b; break;
    case IR_XOR: *r = a ^ b; break;
    case IR_SHL: *r = a << b; break;
    case IR_SHRU: *r = a >> b; break;
    case IR_SHRS: *r = ((sa ^ top) >> b) - (top >> b); break;
    case IR_NEG: *r = 0 - a; break;
    case IR_NOT: *r = ~a; break;
    case IR_SEXT8: *r = sign_extend(a, 8); break;
    case IR_SEXT16: *r = sign_extend(a, 16); break;
    case IR_ZEXT8: *r = a & 0xff; break;
    case IR_ZEXT16: *r = a & 0xffff; break;
    case IR_EQ: *r = a == b; return 1;
    case IR_NE: *r = a != b; return 1;
    case IR_LTU: *r = a < b; return 1;
    case IR_LEU: *r = a <= b; return 1;
    case IR_LTS: *r = (sa ^ top) < (sb ^ top); return 1;
    case IR_LES: *r = (sa ^ top) <= (sb ^ top); return 1;
    default: return 0;
    }
    *r &= mask_of(ty);
    return 1;
}

static int fmt(int ty)
{
    return ty == IT_F32 ? FP32 : FP64;
}

/* Any foldable instruction with constant operands (b is ignored by unary ones). */
int fold_ins(const struct ins *i, uint64_t a, uint64_t b, uint64_t *r)
{
    int c, from = i->ty == IT_F64 ? FP32 : FP64;        /* FCONV */

    switch (i->op) {
    case IR_FADD: *r = fp_add(fmt(i->ty), a, b); return 1;
    case IR_FSUB: *r = fp_sub(fmt(i->ty), a, b); return 1;
    case IR_FMUL: *r = fp_mul(fmt(i->ty), a, b); return 1;
    case IR_FDIV: *r = fp_div(fmt(i->ty), a, b); return 1;
    case IR_FNEG: *r = a ^ (i->ty == IT_F32 ? (uint64_t)1 << 31 : (uint64_t)1 << 63); return 1;
    case IR_FEQ: case IR_FNE: case IR_FLT: case IR_FLE: case IR_FGT: case IR_FGE:
        c = fp_cmp(fmt(i->aty), a, b);
        *r = i->op == IR_FEQ ? c == 0 : i->op == IR_FNE ? c != 0 : i->op == IR_FLT ? c == -1
            : i->op == IR_FLE ? c == -1 || c == 0 : i->op == IR_FGT ? c == 1 : c == 1 || c == 0;
        return 1;
    case IR_FCONV:
        if (fp_cmp(from, a, a) == 2)
            return 0;                   /* the sign of a NaN is not worth getting right */
        *r = fp_conv(from, fmt(i->ty), a);
        return 1;
    case IR_STOF: *r = fp_from_int(fmt(i->ty), i->aty == IT_I32 ? sign_extend(a, 32) : a, 1); return 1;
    case IR_UTOF: *r = fp_from_int(fmt(i->ty), a & mask_of(i->aty), 0); return 1;
    case IR_FTOS: case IR_FTOU:
        *r = fp_to_int(fmt(i->aty), a, i->op == IR_FTOS, i->ty == IT_I32 ? 32 : 64) & mask_of(i->ty);
        return 1;
    case IR_SEXT: *r = sign_extend(a, 32); return 1;
    case IR_ZEXT: case IR_TRUNC: *r = a & 0xffffffffu; return 1;
    case IR_BITCAST: *r = a; return 1;
    default:
        return fold_int(i->op, i->op >= IR_EQ && i->op <= IR_LEU ? i->aty : i->ty, a, b, r);
    }
}
