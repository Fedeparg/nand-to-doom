#include <stdio.h>
#include <unistd.h>

#include "util.h"

int main(void)
{
    char buf[1024];
    progname = "pwd";
    if (!getcwd(buf, sizeof buf)) {
        warn_errno("getcwd");
        return 1;
    }
    puts(buf);
    return finish_output(0);
}
