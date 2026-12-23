/* Reference backend: the same game built for the host, without display, input
 * or sound output. Time is real, but -timedemo runs do not depend on it.
 *
 *   doom-ref -iwad FILE -timedemo demo1 -check 1
 *   doom-ref ... -stopat T -shot OUT.ppm      the screen at game tic T
 *   doom-ref ... -stopat T -frames OUT.rgb    the screen after every tic, 320x200x3 bytes each;
 *     the clock then advances only while the game sleeps, so that it draws every tic */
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

static int virtual_clock;
static uint32_t virtual_ms;

uint32_t DG_GetTicksMs(void)
{
    struct timespec t;
    if (virtual_clock) return virtual_ms;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((long long)t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

void DG_SleepMs(uint32_t ms)
{
    struct timespec t;
    if (virtual_clock) {
        virtual_ms += ms;
        return;
    }
    t.tv_sec = (time_t)(ms / 1000);
    t.tv_nsec = (long)(ms % 1000) * 1000000;
    nanosleep(&t, NULL);
}

/* The mixer runs here too, with a device that swallows everything. */
int n2d_audio_open(int rate) { (void)rate; return 1; }
int n2d_audio_queued(void) { return 0; }
int n2d_audio_write(const short *frames, int n) { (void)frames; return n; }
void n2d_audio_close(void) { }

static FILE *create(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(2);
    }
    return f;
}

static void put_screen(FILE *f)
{
    int i;
    for (i = 0; i < SCREENWIDTH * SCREENHEIGHT; i++) {
        struct color c = colors[I_VideoBuffer[i]];
        putc((int)c.r, f);
        putc((int)c.g, f);
        putc((int)c.b, f);
    }
}

int main(int argc, char **argv)
{
    FILE *frames = NULL, *f;
    int p, i;

    setvbuf(stdout, NULL, _IOLBF, BUFSIZ);
    atexit(check_end);
    for (i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "-frames")) frames = create(argv[i + 1]);
    virtual_clock = frames != NULL;
    doomgeneric_Create(argc, argv);
    while (!check_tic()) {
        doomgeneric_Tick();
        if (frames) put_screen(frames);
    }
    if (frames) fclose(frames);
    p = M_CheckParmWithArgs("-shot", 1);
    if (p) {
        f = create(myargv[p + 1]);
        fprintf(f, "P6\n%d %d\n255\n", SCREENWIDTH, SCREENHEIGHT);
        put_screen(f);
        fclose(f);
    }
    return 0;
}
