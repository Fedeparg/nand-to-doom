/* A small stack machine: instruction dispatch through a switch. */
#include <stdio.h>

enum { PUSH, LOAD, STORE, ADD, SUB, MUL, LT, JZ, JMP, DUP, POP, INDEX, SETINDEX, AND, SHR, CALL, RET, OUT, HALT };

struct vm {
    const int *code;
    int pc, sp, fp;
    int stack[256], vars[16], mem[1024];
    unsigned steps;
};

/* sum = 0; for (i = 0; i < n; i++) { mem[i & 1023] = f(i); sum += mem[(i >> 1) & 1023]; } */
static const int program[] = {
    PUSH, 0, STORE, 0,                  /* 0: sum = 0 */
    PUSH, 0, STORE, 1,                  /* 4: i = 0 */
    LOAD, 1, LOAD, 2, LT, JZ, 47,       /* 8 */
    LOAD, 1, CALL, 50,                  /* 15 */
    LOAD, 1, PUSH, 1023, AND, SETINDEX, /* 19 */
    LOAD, 1, PUSH, 1, SHR, PUSH, 1023, AND, INDEX,      /* 25 */
    LOAD, 0, ADD, STORE, 0,             /* 34 */
    LOAD, 1, PUSH, 1, ADD, STORE, 1,    /* 39 */
    JMP,                                /* 46 */
    8,                                  /* 47: patched target, see main */
    LOAD, 0,
    DUP, DUP, MUL, PUSH, 3, SUB, RET,   /* 50: f(x) = x * x - 3, plus x left on the stack */
    0
};

static int run(struct vm *m)
{
    int *s = m->stack;
    int a;

    for (;;) {
        m->steps++;
        switch (m->code[m->pc++]) {
        case PUSH: s[m->sp++] = m->code[m->pc++]; break;
        case LOAD: s[m->sp++] = m->vars[m->code[m->pc++]]; break;
        case STORE: m->vars[m->code[m->pc++]] = s[--m->sp]; break;
        case ADD: a = s[--m->sp]; s[m->sp - 1] += a; break;
        case SUB: a = s[--m->sp]; s[m->sp - 1] -= a; break;
        case MUL: a = s[--m->sp]; s[m->sp - 1] *= a; break;
        case LT: a = s[--m->sp]; s[m->sp - 1] = s[m->sp - 1] < a; break;
        case JZ: a = m->code[m->pc++]; if (!s[--m->sp]) m->pc = a; break;
        case JMP: m->pc = m->code[m->pc]; break;
        case DUP: s[m->sp] = s[m->sp - 1]; m->sp++; break;
        case POP: m->sp--; break;
        case INDEX: s[m->sp - 1] = m->mem[s[m->sp - 1]]; break;
        case SETINDEX: a = s[--m->sp]; m->mem[a] = s[--m->sp]; break;
        case AND: a = s[--m->sp]; s[m->sp - 1] &= a; break;
        case SHR: a = s[--m->sp]; s[m->sp - 1] >>= a; break;
        case CALL:                      /* the argument stays on top of the return address */
            a = s[m->sp - 1];
            s[m->sp - 1] = m->pc + 1;
            s[m->sp++] = a;
            m->pc = m->code[m->pc];
            break;
        case RET:
            a = s[--m->sp];
            m->pc = s[--m->sp];
            s[m->sp++] = a;
            break;
        case OUT: printf("out %d\n", s[--m->sp]); break;
        case HALT: return s[m->sp - 1];
        default: return -1;
        }
    }
}

int main(void)
{
    static struct vm m;
    static int code[80];
    int i, k = 0;

    /* DUP in f leaves one copy too many: drop it here, and end the program */
    for (i = 0; i < 48; i++)
        code[i] = program[i];
    code[14] = 60;                      /* loop exit */
    code[18] = 50;
    code[50] = DUP;
    code[51] = MUL;
    code[52] = PUSH;
    code[53] = 3;
    code[54] = SUB;
    code[55] = RET;
    code[60] = LOAD;
    code[61] = 0;
    code[62] = OUT;
    code[63] = PUSH;
    code[64] = 7;
    code[65] = HALT;
    for (i = 0; i < 4; i++) {
        m.code = code;
        m.pc = m.sp = 0;
        m.vars[2] = 1500 + i;
        k += run(&m);
    }
    printf("steps %u %d\n", m.steps, k);
    return 0;
}
