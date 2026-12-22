/* Shared by gen_vectors.c (host) and target_test.c. */
#ifndef N2D_RT_OPS_H
#define N2D_RT_OPS_H

enum {
    OP_ADDSF, OP_SUBSF, OP_MULSF, OP_DIVSF, OP_CMPSF, OP_NEGSF, OP_EXT,
    OP_FIXSFSI, OP_FIXSFDI, OP_FIXUNSSFSI, OP_FIXUNSSFDI,
    OP_ADDDF, OP_SUBDF, OP_MULDF, OP_DIVDF, OP_CMPDF, OP_NEGDF, OP_TRUNC,
    OP_FIXDFSI, OP_FIXDFDI, OP_FIXUNSDFSI, OP_FIXUNSDFDI,
    OP_MULDI, OP_UDIVDI, OP_UMODDI, OP_DIVDI, OP_MODDI, OP_ASHLDI, OP_LSHRDI,
    OP_ASHRDI, OP_CMPDI, OP_UCMPDI, OP_FLOATSISF, OP_FLOATSIDF,
    OP_FLOATUNSISF, OP_FLOATUNSIDF, OP_FLOATDISF, OP_FLOATDIDF,
    OP_FLOATUNDISF, OP_FLOATUNDIDF, OP_POPCOUNTDI, OP_BSWAPDI, OP_CLZDI,
    OP_CTZDI
};

/* One bit per relational operator, so the compiler emits each comparison
 * call and tests its result the way it normally does. */
#define CMPBITS(x, y) \
    ((uint64_t)(((x) == (y)) | ((x) != (y)) << 1 | ((x) < (y)) << 2 \
                | ((x) <= (y)) << 3 | ((x) > (y)) << 4 | ((x) >= (y)) << 5))

#endif
