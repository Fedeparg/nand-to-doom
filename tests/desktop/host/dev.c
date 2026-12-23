/* desktop/wm/dev.c for a Linux host: the screen is the file $N2D_FB and the
 * input device the pipe $N2D_INPUT, both handled by tests/desktop/desk.py. */
#include "../../../desktop/wm/wm.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

struct surf screen;
static int input = -1;

int dev_open(int w, int h)
{
    size_t len = (size_t)w * (size_t)h * 4;
    int fd = open(getenv("N2D_FB"), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    void *p;
    if (fd < 0 || ftruncate(fd, (off_t)len) < 0) {
        perror("N2D_FB");
        return -1;
    }
    p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) return -1;
    surf_init(&screen, p, w, h, w);
    input = open(getenv("N2D_INPUT"), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    return 0;
}


void dev_retake(void)
{
    unsigned ev[64];
    while (dev_read_input(ev, 64) > 0) {}
}

void dev_close(void) {}
void dev_present(void) {}
int dev_input_fd(void) { return input; }

int dev_read_input(unsigned *ev, int max)
{
    long n = (long)read(input, ev, (size_t)max * 4);
    return n > 0 ? (int)n / 4 : 0;
}
