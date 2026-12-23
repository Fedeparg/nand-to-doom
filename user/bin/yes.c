#include <string.h>
#include <unistd.h>

#include "util.h"

int main(int argc, char **argv)
{
    struct buf line = { NULL, 0, 0 }, block = { NULL, 0, 0 };
    int i;

    progname = "yes";
    for (i = 1; i < argc; i++) {
        if (i > 1)
            buf_addc(&line, ' ');
        buf_puts(&line, argv[i]);
    }
    if (argc < 2)
        buf_addc(&line, 'y');
    buf_addc(&line, '\n');
    while (block.n < 2048)
        buf_add(&block, line.p, line.n);
    while (!write_all(1, block.p, block.n))
        ;
    return 1;
}
