#include "mini.h"

int main(int argc, char **argv);
int main(int argc, char **argv)
{
    dprint(1, "Hello from user mode! pid %d, %s\n", sys_getpid(), argc > 1 ? argv[1] : "no arguments");
    return 0;
}
