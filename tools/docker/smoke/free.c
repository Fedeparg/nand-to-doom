/* Freestanding C check: no libc, no libgcc. */
static volatile int x = 6;
void _start(void)
{
    int r = x * 7 / 1;
    register int a0 __asm__("a0") = r != 42;
    register int a7 __asm__("a7") = 93;
    __asm__ volatile("ecall" : : "r"(a0), "r"(a7));
    for (;;) {}
}
