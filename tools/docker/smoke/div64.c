/* Needs libgcc (__udivdi3): used only to see which multilib gets linked. */
volatile unsigned long long n = 1000, d = 7, q;
void _start(void) { q = n / d; for (;;) {} }
