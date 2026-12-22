#include "mini.h"

int main(int argc, char **argv);
int main(int argc, char **argv)
{
    int i;
    for (i = 1; i < argc; i++) dprint(1, i + 1 < argc ? "%s " : "%s", argv[i]);
    dprint(1, "\n");
    return 0;
}
