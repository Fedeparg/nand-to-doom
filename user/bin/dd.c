/* dd [if=file] [of=file] [bs=n] [count=n] [skip=n] [seek=n] [conv=notrunc] [status=none] */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "util.h"

static unsigned long number(const char *s)
{
    char *end;
    unsigned long v = strtoul(s, &end, 10);
    if (end == s)
        die(1, "invalid number: %s", s);
    if (*end == 'k' || *end == 'K')
        v *= 1024, end++;
    else if (*end == 'M')
        v *= 1048576, end++;
    else if (*end == 'b')
        v *= 512, end++;
    if (*end)
        die(1, "invalid number: %s", s);
    return v;
}

int main(int argc, char **argv)
{
    const char *ifile = NULL, *ofile = NULL;
    unsigned long bs = 512, count = 0, skip = 0, seek = 0, full = 0, part = 0, ofull = 0,
                  opart = 0, bytes = 0, k;
    int i, in = 0, out = 1, limited = 0, notrunc = 0, quiet = 0, status = 0;
    char *block;

    progname = "dd";
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strncmp(a, "if=", 3))
            ifile = a + 3;
        else if (!strncmp(a, "of=", 3))
            ofile = a + 3;
        else if (!strncmp(a, "bs=", 3))
            bs = number(a + 3);
        else if (!strncmp(a, "count=", 6))
            count = number(a + 6), limited = 1;
        else if (!strncmp(a, "skip=", 5))
            skip = number(a + 5);
        else if (!strncmp(a, "seek=", 5))
            seek = number(a + 5);
        else if (!strcmp(a, "conv=notrunc"))
            notrunc = 1;
        else if (!strcmp(a, "status=none"))
            quiet = 1;
        else
            die(1, "unknown operand %s", a);
    }
    if (!bs || bs > 16u * 1048576u)
        die(1, "invalid block size");
    block = xmalloc(bs);
    if (ifile && (in = open(ifile, O_RDONLY)) < 0) {
        warn_errno(ifile);
        return 1;
    }
    if (ofile && (out = open(ofile, O_WRONLY | O_CREAT | (notrunc || seek ? 0 : O_TRUNC), 0666)) < 0) {
        warn_errno(ofile);
        return 1;
    }
    if (skip && lseek(in, (off_t)(skip * bs), SEEK_CUR) < 0)
        for (k = 0; k < skip; k++)
            if (read(in, block, bs) <= 0)
                break;
    if (seek) {
        if (lseek(out, (off_t)(seek * bs), SEEK_CUR) < 0) {
            warn_errno("seek");
            return 1;
        }
        if (ofile && !notrunc && ftruncate(out, (off_t)(seek * bs))) {
            /* devices cannot be truncated: nothing to do */
        }
    }
    for (k = 0; !limited || k < count; k++) {
        ssize_t r = read(in, block, bs);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0) {
            warn_errno("read");
            status = 1;
        }
        if (r <= 0)
            break;
        if ((unsigned long)r == bs)
            full++;
        else
            part++;
        if (write_all(out, block, (size_t)r)) {
            warn_errno("write");
            status = 1;
            break;
        }
        bytes += (unsigned long)r;
        if ((unsigned long)r == bs)
            ofull++;
        else
            opart++;
    }
    if (!quiet)
        fprintf(stderr, "%lu+%lu records in\n%lu+%lu records out\n%lu bytes copied\n",
                full, part, ofull, opart, bytes);
    return status;
}
