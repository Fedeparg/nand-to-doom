/* Compile-only: <math.h> and n2d_math.h must agree on every prototype. */
#include <math.h>

#include "n2d_math.h"

typedef char n2d_header_check[FP_NORMAL == 4 && FP_ILOGB0 < 0 ? 1 : -1];
