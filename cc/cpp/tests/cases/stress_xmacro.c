// flags: -Iinc
enum op {
#define X(name, code, text, fmt, f7) OP_##name,
#include "opcodes.def"
#undef X
    OP_COUNT
};
static const char *const op_names[] = {
#define X(name, ...) [OP_##name] = #name,
#include "opcodes.def"
#undef X
};
#define X(name, code, text, fmt, f7) \
    static int emit_##name(int rd, int rs1, int rs2) { \
        return encode_##fmt(code, f7, rd, rs1, rs2); /* text */ \
    }
#include "opcodes.def"
#undef X
void dispatch(int op) {
    switch (op) {
#define X(name, code, text, fmt, f7) case OP_##name: trace(text, __LINE__); emit_##name(1, 2, 3); break;
#include "opcodes.def"
#undef X
    default: break;
    }
}
#define COUNT(...) + 1
#define X COUNT
int count = 0
#include "opcodes.def"
;
#undef X
