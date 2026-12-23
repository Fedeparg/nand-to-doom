/* Reference backend: the same game built for the host, without display, input
 * or sound output. Time is real, but -timedemo runs do not depend on it.
 *
 *   doom-ref -iwad FILE -timedemo demo1 -check 1
 *   doom-ref ... -stopat T -shot OUT.ppm      the screen at game tic T */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "doomgeneric.h"
#include "i_video.h"
#include "m_argv.h"
#include "n2d_check.h"
#include "n2d_sound.h"

void DG_Init(void) { check_init(); }
void DG_DrawFrame(void) { }
void DG_SetWindowTitle(const char *title) { (void)title; }

int DG_GetKey(int *pressed, unsigned char *key)
{
    (void)pressed;
    (void)key;
    return 0;
}

uint32_t DG_GetTicksMs(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((long long)t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

void DG_SleepMs(uint32_t ms)
{
    struct timespec t;
    t.tv_sec = (time_t)(ms / 1000);
    t.tv_nsec = (long)(ms % 1000) * 1000000;
    nanosleep(&t, NULL);
}

/* The mixer runs here too, with a device that swallows everything. */
int n2d_audio_open(int rate) { (void)rate; return 1; }
int n2d_audio_queued(void) { return 0; }
void n2d_audio_write(const short *frames, int n) { (void)frames; (void)n; }
void n2d_audio_close(void) { }

static void screenshot(const char *path)
{
    FILE *f = fopen(path, "wb");
    int i;
    if (!f) {
        perror(path);
        exit(2);
    }
    fprintf(f, "P6\n%d %d\n255\n", SCREENWIDTH, SCREENHEIGHT);
    for (i = 0; i < SCREENWIDTH * SCREENHEIGHT; i++) {
        struct color c = colors[I_VideoBuffer[i]];
        putc((int)c.r, f);
        putc((int)c.g, f);
        putc((int)c.b, f);
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    int p;

    setvbuf(stdout, NULL, _IOLBF, BUFSIZ);
    atexit(check_end);
    doomgeneric_Create(argc, argv);
    while (!check_tic()) doomgeneric_Tick();
    p = M_CheckParmWithArgs("-shot", 1);
    if (p) screenshot(myargv[p + 1]);
    return 0;
}
