#include "escape.h"
#include "util.h"

int main(int argc, char **argv)
{
    progname = "printf";
    return finish_output(do_printf(argc, argv));
}
