/* Switch tables, strings, initialised data, function pointers, recursion. */
#include "rt.h"

static const char *const words[] = {"zero", "one", "two", "three", "four"};
int counter = 7;
static int hidden[64];
const int table[10] = {3, 1, 4, 1, 5, 9, 2, 6, 5, 3};
struct op { const char *name; int (*fn)(int, int); };
static int add(int a, int b) { return a + b; }
static int sub(int a, int b) { return a - b; }
static int mul(int a, int b) { return a * b; }
struct op ops[] = {{"add", add}, {"sub", sub}, {"mul", mul}};

static int sw(int x)
{
    switch (x) {
    case 0: return 11;
    case 1: return 23;
    case 2: return counter;
    case 3: return table[x];
    case 4: return 47;
    case 5: return 59;
    case 6: return 61;
    case 7: return 71;
    default: return -1;
    }
}

static int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

int main(void)
{
    int i, h = 0;
    for (i = -1; i < 10; i++)
        printk("sw(%d)=%d\n", i, sw(i));
    for (i = 0; i < 3; i++)
        printk("%s: %d\n", ops[i].name, ops[i].fn(100, 7));
    for (i = 0; i < 64; i++)
        hidden[i] = i * i + counter++;
    for (i = 0; i < 64; i++)
        h = h * 31 + hidden[i];
    printk("%x %s %d %d\n", h, words[3], fib(18), counter);
    return h & 127;
}
