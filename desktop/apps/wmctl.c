/* wmctl: talks to the running desktop from a shell, mostly for tests.
 *   dump         what is on the screen, in words
 *   shot FILE    the screen as a PPM image
 *   anything else is a command of the server: stats, layout us|es, run PROGRAM, close TITLE, repaint, quit
 * An unknown command says so and fails. */
#include "../lib/wmproto.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static int shot(const char *file)
{
    unsigned mode[2] = { 1024, 768 }, x, y;
    int fd = open(getenv("N2D_FB") ? getenv("N2D_FB") : "/dev/fb0", O_RDWR);
    static unsigned char line[4096 * 3];
    const uint32_t *px;
    FILE *f;

    if (fd < 0) {
        fprintf(stderr, "wmctl: no screen: %s\n", strerror(errno));
        return 1;
    }
    if (!getenv("N2D_FB")) ioctl(fd, N2D_IOC_FB_GETMODE, mode);
    px = mmap(NULL, (size_t)mode[0] * mode[1] * 4, PROT_READ, MAP_SHARED, fd, 0);
    f = px == MAP_FAILED ? NULL : fopen(file, "wb");
    if (!f) {
        fprintf(stderr, "wmctl: %s: %s\n", file, strerror(errno));
        return 1;
    }
    fprintf(f, "P6\n%u %u\n255\n", mode[0], mode[1]);
    for (y = 0; y < mode[1]; y++) {
        unsigned char *q = line;
        for (x = 0; x < mode[0]; x++) {
            uint32_t p = *px++;
            *q++ = (unsigned char)(p >> 16);
            *q++ = (unsigned char)(p >> 8);
            *q++ = (unsigned char)p;
        }
        fwrite(line, 3, mode[0], f);
    }
    if (fclose(f)) {
        fprintf(stderr, "wmctl: %s: %s\n", file, strerror(errno));
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    static struct conn c;
    static char line[1024];
    struct wmsg m;
    struct pollfd p;
    char *text;
    int i, fd, status = 0;

    if (argc < 2) {
        fprintf(stderr, "usage: wmctl dump | shot FILE | stats | layout us|es | run PROGRAM | close TITLE | repaint | quit\n");
        return 2;
    }
    if (!strcmp(argv[1], "shot") && argc == 3) return shot(argv[2]);
    for (i = 1; i < argc; i++) {
        if (strlen(line) + strlen(argv[i]) + 2 > sizeof line) return 2;
        if (i > 1) strcat(line, " ");
        strcat(line, argv[i]);
    }
    fd = wm_connect();
    if (fd < 0) {
        fprintf(stderr, "wmctl: cannot reach the desktop: %s\n", strerror(errno));
        return 1;
    }
    conn_init(&c, fd);
    conn_send(&c, C_COMMAND, 0, 0, 0, 0, 0, 0, line, (int)strlen(line));
    p.fd = fd;
    p.events = POLLIN;
    for (;;) {
        while (conn_next(&c, &m, &text)) {
            if (m.type != S_TEXT) continue;
            if (!strncmp(text, "unknown", 7)) status = 1;
            fputs(text, stdout);
            if (m.a) return status;
        }
        if (c.dead) return !strcmp(argv[1], "quit") ? 0 : 1;
        if (poll(&p, 1, 10000) <= 0) {
            fprintf(stderr, "wmctl: no answer\n");
            return 1;
        }
        conn_fill(&c);
    }
}
