/* doomgeneric backend for the N2D system: /dev/fb0, /dev/input, /dev/audio.
 *
 * The game is built with CMAP256 at 320x200, so doomgeneric leaves the paletted
 * screen in I_VideoBuffer and the palette in colors[]; the only per-pixel work
 * is one table lookup and one store into the mapped framebuffer. A missing
 * device is not an error: the game runs without it. */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "d_event.h"
#include "doomgeneric.h"
#include "doomkeys.h"
#include "i_video.h"
#include "m_argv.h"
#include "m_controls.h"
#include "n2d_check.h"
#include "n2d_sound.h"

#ifndef DOOM_IWAD
#define DOOM_IWAD "/usr/share/doom/freedoom1.wad"
#endif

/* ---- video ---- */

static int fb = -1, scale = 1;
static unsigned int old_mode[2], mode[2];
static uint32_t *screen;
static uint32_t rgb[256];

static void video_open(void)
{
    unsigned int want[2];
    void *p;
    int arg = M_CheckParmWithArgs("-scale", 1);

    if (arg) scale = atoi(myargv[arg + 1]);
    if (scale < 1 || scale > 3) scale = 1;
    fb = open("/dev/fb0", O_RDWR);
    if (fb < 0) {
        printf("doom: no display: %s\n", strerror(errno));
        return;
    }
    want[0] = (unsigned int)(SCREENWIDTH * scale);
    want[1] = (unsigned int)(SCREENHEIGHT * scale);
    ioctl(fb, N2D_IOC_FB_GETMODE, old_mode);
    ioctl(fb, N2D_IOC_FB_SETMODE, want);
    ioctl(fb, N2D_IOC_FB_GETMODE, mode);
    p = mmap(NULL, mode[0] * mode[1] * 4, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    if (mode[0] < want[0] || mode[1] < want[1] || p == MAP_FAILED) {
        printf("doom: cannot use the display\n");
        return;
    }
    screen = p;
    memset(screen, 0, mode[0] * mode[1] * 4);
}

static void video_close(void)
{
    if (fb < 0) return;
    if (screen) memset(screen, 0, mode[0] * mode[1] * 4);
    ioctl(fb, N2D_IOC_FB_SETMODE, old_mode);
    ioctl(fb, N2D_IOC_FB_PRESENT);
    close(fb);
    fb = -1;
    screen = NULL;
}

void DG_DrawFrame(void)
{
    const byte *in = I_VideoBuffer, *end;
    uint32_t *out = screen;
    unsigned int skip;
    int x, y, i;
    boolean redraw = palette_changed;

    n2d_sound_pump();
    if (!screen) return;
    if (DG_ScreenBuffer != I_VideoBuffer) {     /* I_FinishUpdate copies one to the other: save the work */
        free(DG_ScreenBuffer);
        DG_ScreenBuffer = I_VideoBuffer;
    }
    if (palette_changed) {
        for (i = 0; i < 256; i++)
            rgb[i] = (uint32_t)colors[i].r << 16 | (uint32_t)colors[i].g << 8 | colors[i].b;
        palette_changed = false;
    }
    if (scale == 1 && mode[0] == SCREENWIDTH) {
        static uint32_t shown[SCREENWIDTH * SCREENHEIGHT / 4];
        const uint32_t *word = (const uint32_t *)(const void *)in;  /* zone memory is aligned */
        uint32_t *old = shown;
        /* Skip what the framebuffer already has: the status bar, a still view. */
        for (end = in + SCREENWIDTH * SCREENHEIGHT; in != end; in += 8, out += 8, word += 2, old += 2) {
            uint32_t a = word[0], b = word[1];
            if (a == old[0] && b == old[1] && !redraw) continue;
            old[0] = a;
            old[1] = b;
            out[0] = rgb[in[0]];
            out[1] = rgb[in[1]];
            out[2] = rgb[in[2]];
            out[3] = rgb[in[3]];
            out[4] = rgb[in[4]];
            out[5] = rgb[in[5]];
            out[6] = rgb[in[6]];
            out[7] = rgb[in[7]];
        }
    } else {
        skip = mode[0] - (unsigned int)(SCREENWIDTH * scale);
        for (y = 0; y < SCREENHEIGHT; y++, in += SCREENWIDTH) {
            const uint32_t *line = out;
            for (x = 0; x < SCREENWIDTH; x++) {
                uint32_t c = rgb[in[x]];
                for (i = 0; i < scale; i++) *out++ = c;
            }
            out += skip;
            for (i = 1; i < scale; i++, out += mode[0])
                memcpy(out, line, (size_t)(SCREENWIDTH * scale) * 4);
        }
    }
    ioctl(fb, N2D_IOC_FB_PRESENT);
}

void DG_SetWindowTitle(const char *title) { (void)title; }

/* ---- keyboard and mouse ---- */

static int input = -1;
static unsigned int ev[64];         /* read ahead from the device */
static int ev_n, ev_at;
static int buttons;
static boolean wasd, mouse_walk, bound;

/* USB HID usages 0x04.. (letters and digits are handled apart) */
static unsigned char doom_key(unsigned int usage)
{
    static const unsigned char other[] = {          /* 0x28 .. 0x38 */
        KEY_ENTER, KEY_ESCAPE, KEY_BACKSPACE, KEY_TAB, ' ', KEY_MINUS, KEY_EQUALS, '[', ']', '\\', '\\',
        ';', '\'', '`', ',', '.', '/'
    };
    static const unsigned char cursor[] = {         /* 0x46 .. 0x63 */
        KEY_PRTSCR, KEY_SCRLCK, KEY_PAUSE, KEY_INS, KEY_HOME, KEY_PGUP, KEY_DEL, KEY_END, KEY_PGDN,
        KEY_RIGHTARROW, KEY_LEFTARROW, KEY_DOWNARROW, KEY_UPARROW, KEY_NUMLOCK,
        KEYP_DIVIDE, KEYP_MULTIPLY, KEYP_MINUS, KEYP_PLUS, KEYP_ENTER, KEYP_1, KEYP_2, KEYP_3, KEYP_4,
        KEYP_5, KEYP_6, KEYP_7, KEYP_8, KEYP_9, KEYP_0, KEYP_PERIOD
    };
    static const unsigned char modifier[] = {       /* 0xe0 .. 0xe7 */
        KEY_RCTRL, KEY_RSHIFT, KEY_RALT, 0, KEY_RCTRL, KEY_RSHIFT, KEY_RALT, 0
    };
    if (usage >= 0x04 && usage <= 0x1d) return (unsigned char)('a' + (usage - 0x04));
    if (usage >= 0x1e && usage <= 0x26) return (unsigned char)('1' + (usage - 0x1e));
    if (usage == 0x27) return '0';
    if (usage >= 0x28 && usage <= 0x38) return other[usage - 0x28];
    if (usage == 0x39) return KEY_CAPSLOCK;
    if (usage >= 0x3a && usage <= 0x43) return (unsigned char)(KEY_F1 + (usage - 0x3a));
    if (usage == 0x44) return KEY_F11;
    if (usage == 0x45) return KEY_F12;
    if (usage >= 0x46 && usage <= 0x63) return cursor[usage - 0x46];
    if (usage >= 0xe0 && usage <= 0xe7) return modifier[usage - 0xe0];
    return 0;
}

/* doomgeneric's default bindings are key codes of its own that no keyboard
 * sends and that cannot be typed into a savegame name; use the original ones
 * unless the configuration file has something else. */
static void bind_keys(void)
{
    if (key_fire == KEY_FIRE) key_fire = KEY_RCTRL;
    if (key_use == KEY_USE) key_use = ' ';
    if (key_strafeleft == KEY_STRAFE_L) key_strafeleft = ',';
    if (key_straferight == KEY_STRAFE_R) key_straferight = '.';
    if (wasd) {
        key_up = 'w';
        key_down = 's';
        key_strafeleft = 'a';
        key_straferight = 'd';
    }
    bound = true;
}

static void input_open(void)
{
    wasd = M_CheckParm("-wasd") > 0;
    mouse_walk = M_CheckParm("-mousewalk") > 0;
    input = open("/dev/input", O_RDONLY | O_NONBLOCK);
    if (input < 0) return;
    /* what was typed before the game started is not for the game */
    while (read(input, ev, sizeof ev) > 0) { }
}

static int next_event(unsigned int *e)
{
    if (ev_at == ev_n) {
        int n = input >= 0 ? (int)read(input, ev, sizeof ev) : 0;
        ev_at = 0;
        ev_n = n > 0 ? n / 4 : 0;
        if (!ev_n) return 0;
    }
    *e = ev[ev_at++];
    return 1;
}

static void post_mouse(int dx, int dy)
{
    event_t e;
    e.type = ev_mouse;
    e.data1 = buttons;
    e.data2 = dx * 4;
    e.data3 = mouse_walk ? -dy * 4 : 0;
    e.data4 = 0;
    D_PostEvent(&e);
}

/* 12-bit two's complement */
static int signed12(unsigned int v) { return (int)((v & 0xfff) ^ 0x800) - 0x800; }

int DG_GetKey(int *pressed, unsigned char *key)
{
    unsigned int e;
    int dx = 0, dy = 0, moved = 0;

    if (!bound) bind_keys();
    while (next_event(&e)) {
        unsigned int type = e >> 24;
        if (type == N2D_EV_MOUSE_MOVE) {            /* joined into one event */
            dx += signed12(e >> 12);
            dy += signed12(e);
            moved = 1;
            continue;
        }
        if (moved) post_mouse(dx, dy);
        dx = dy = moved = 0;
        if (type == N2D_EV_KEY_DOWN || type == N2D_EV_KEY_UP) {
            *key = doom_key(e & 0xffff);
            *pressed = type == N2D_EV_KEY_DOWN;
            if (*key) return 1;
        } else if (type == N2D_EV_MOUSE_BTN && (e & 0xff) < 3) {
            int bit = 1 << (e & 0xff);
            buttons = e & 0x100 ? buttons | bit : buttons & ~bit;
            post_mouse(0, 0);
        }
    }
    if (moved) post_mouse(dx, dy);
    return 0;
}

/* ---- sound device ---- */

static int audio = -1;

int n2d_audio_open(int rate)
{
    audio = open("/dev/audio", O_WRONLY | O_NONBLOCK);
    if (audio < 0) return 0;
    return ioctl(audio, N2D_IOC_AUDIO_SETRATE, rate) == 0;
}

int n2d_audio_queued(void) { return ioctl(audio, N2D_IOC_AUDIO_LEVEL); }

int n2d_audio_write(const short *frames, int n)
{
    int r = (int)write(audio, frames, (size_t)n * 4);
    return r > 0 ? r / 4 : 0;
}

void n2d_audio_close(void)
{
    close(audio);
    audio = -1;
}

/* ---- time ---- */

uint32_t DG_GetTicksMs(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)t.tv_sec * 1000 + (uint32_t)t.tv_nsec / 1000000;
}

void DG_SleepMs(uint32_t ms)
{
    struct timespec t;
    memset(&t, 0, sizeof t);
    t.tv_sec = ms / 1000;
    t.tv_nsec = (int)(ms % 1000) * 1000000;
    nanosleep(&t, NULL);
}

/* The game's only need of the mathematics library, in the mouse speed test
 * screen. Remove when libm is part of libc.a. */
double fabs(double x) { return x < 0 ? -x : x; }

/* ---- start and end ---- */

static void on_interrupt(int sig)
{
    video_close();
    _exit(128 + sig);
}

void DG_Init(void)
{
    atexit(video_close);
    signal(SIGINT, on_interrupt);
    signal(SIGTERM, on_interrupt);
    check_init();
    video_open();
    input_open();
}

static int has_arg(int argc, char **argv, const char *name)
{
    int i;
    for (i = 1; i < argc; i++)
        if (!strcmp(argv[i], name)) return 1;
    return 0;
}

int main(int argc, char **argv)
{
    static char iwad[] = "-iwad", path[] = DOOM_IWAD, mb[] = "-mb", size[] = "24", nogui[] = "-nogui";
    char **args = malloc((size_t)(argc + 6) * sizeof *args);
    int i, n = 0;

    if (!args) return 1;
    setvbuf(stdout, NULL, _IOLBF, BUFSIZ);
    for (i = 0; i < argc; i++) args[n++] = argv[i];
    if (!has_arg(argc, argv, iwad)) {
        args[n++] = iwad;
        args[n++] = path;
    }
    if (!has_arg(argc, argv, mb)) {     /* enough to keep a level's graphics cached */
        args[n++] = mb;
        args[n++] = size;
    }
    args[n++] = nogui;                  /* I_Error would look for a dialogue program */
    args[n] = NULL;

    atexit(check_end);
    doomgeneric_Create(n, args);
    while (!check_tic()) doomgeneric_Tick();
    /* -stopat: end at once, leaving the frame on the screen */
    check_end();
    fflush(stdout);
    _exit(0);
}
