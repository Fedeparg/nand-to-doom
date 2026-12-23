/* Screen and input devices of the N2D machine. tests/desktop/host/dev.c is the
 * same for a Linux host. */
#include "wm.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

struct surf screen;
static int fb = -1, input = -1;
static unsigned int mode[2], old_mode[2];

/* The kernel keeps the events that nobody has read. */
static void drop_input(void)
{
    unsigned ev[64];
    while (dev_read_input(ev, 64) > 0) {}
}

int dev_open(int w, int h)
{
    void *p;

    fb = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fb < 0) {
        fprintf(stderr, "desktop: no screen: %s\n", strerror(errno));
        return -1;
    }
    input = open("/dev/input", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (input < 0) fprintf(stderr, "desktop: no keyboard or mouse: %s\n", strerror(errno));
    ioctl(fb, N2D_IOC_FB_GETMODE, old_mode);
    mode[0] = (unsigned int)w;
    mode[1] = (unsigned int)h;
    if (ioctl(fb, N2D_IOC_FB_SETMODE, mode) < 0) ioctl(fb, N2D_IOC_FB_GETMODE, mode);
    p = mmap(NULL, mode[0] * mode[1] * 4, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    if (p == MAP_FAILED) {
        fprintf(stderr, "desktop: cannot map the screen: %s\n", strerror(errno));
        return -1;
    }
    surf_init(&screen, p, (int)mode[0], (int)mode[1], (int)mode[0]);
    drop_input();                       /* typed and clicked before there was a desktop to see */
    return 0;
}

void dev_retake(void)
{
    ioctl(fb, N2D_IOC_FB_SETMODE, mode);
    drop_input();
}

void dev_close(void)
{
    memset(screen.px, 0, (size_t)screen.w * (size_t)screen.h * 4);
    ioctl(fb, N2D_IOC_FB_SETMODE, old_mode);
    ioctl(fb, N2D_IOC_FB_PRESENT);
}

void dev_present(void) { ioctl(fb, N2D_IOC_FB_PRESENT); }
int dev_input_fd(void) { return input; }

int dev_read_input(unsigned *ev, int max)
{
    long n = input < 0 ? 0 : (long)read(input, ev, (size_t)max * 4);
    return n > 0 ? (int)n / 4 : 0;
}
