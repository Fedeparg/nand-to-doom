/* Cases: 4
 * Review finding 9: an endless loop without a body, entered by a conditional branch
 * ("if (c) for (;;) ;"), was removed by the jump clean-up after register allocation: the
 * branch was turned around to lead where the loop's own jump led, which is the loop,
 * the jump was deleted, and the program ran on into whatever followed.
 * Each case prints a line and must then stay in its loop: run-hang gives it a few
 * seconds and wants it still running, with nothing more printed. */
#include <stdio.h>
#include <stdlib.h>

volatile int vz;
static int n;

static void note(void) { n++; }

static void spin0(int c) { if (c) for (;;) ; note(); }
static void spin1(int c) { if (c) { again: goto again; } note(); }
static int spin2(int c) { if (c == 3) { for (;;) ; } return c + 1; }
static void spin3(int c) { do { if (c) for (;;) ; note(); } while (vz); }

/* through these the functions stay functions when inlining is on */
static void (*volatile p0)(int) = spin0, (*volatile p1)(int) = spin1, (*volatile p3)(int) = spin3;
static int (*volatile p2)(int) = spin2;

int main(int argc, char **argv)
{
    int k = argc > 1 ? atoi(argv[1]) : 0;

    /* the paths around the loops first */
    p0(vz);
    p1(vz);
    p3(vz);
    printf("case %d: %d %d, spinning\n", k, n, p2(vz + 1));
    fflush(stdout);
    switch (k) {
    case 0:
        p0(1 + vz);
        break;
    case 1:
        p1(1 + vz);
        break;
    case 2:
        n = p2(3 + vz);
        break;
    default:
        p3(1 + vz);
        break;
    }
    printf("BAD: case %d left its loop\n", k);
    return 1;
}
