#include "escape.h"
#include "util.h"

int main(int argc, char **argv)
{
    progname = "echo";
    return finish_output(do_echo(argc, argv));
}
