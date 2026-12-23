/* ln: the v1 kernel has no link or symlink system call (see CONTRACT note in
 * the report), so this can only say so. */
#include "util.h"

int main(void)
{
    progname = "ln";
    warn("this kernel cannot create links; use cp");
    return 1;
}
