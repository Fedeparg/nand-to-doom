/* Sound effects: a software mixer for the samples of the WAD; and the glue
 * between the game and the synthesizer of n2d_music.c.
 *
 * A sound lump is { u16 format = 3, u16 rate, u32 length } followed by unsigned
 * 8-bit mono samples; the first and last 16 of them are padding. Every channel
 * steps through its samples in 16.16 fixed point (no interpolation) and is
 * added to a stereo buffer, and so is the music. */
#include <stdio.h>
#include <string.h>

#include "deh_str.h"
#include "doomtype.h"
#include "i_sound.h"
#include "i_system.h"
#include "m_misc.h"
#include "w_wad.h"
#include "z_zone.h"
#include "n2d_music.h"
#include "n2d_sound.h"

#define RATE 22050
#define LATENCY (RATE / 12)         /* frames kept queued: 83 ms, over two frames at 35 fps */
#define BLOCK 256
#define CHANNELS 16
#define PAD 16

struct channel {
    const byte *pos;                /* next sample; NULL = free */
    const byte *end;
    unsigned int frac, step;        /* 16.16 */
    int left, right;                /* 0..127 */
    int lump;
};

static struct channel chan[CHANNELS];
static boolean prefix, active;
unsigned int n2d_sound_frames, n2d_sound_audible, n2d_sound_lost;

/* configuration variables that i_sound.c and m_config.c expect */
int use_libsamplerate = 0;
float libsamplerate_scale = 0.65f;

static int limit(int v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : v; }

static void channel_stop(int c)
{
    int i;
    if (!chan[c].pos) return;
    chan[c].pos = NULL;
    for (i = 0; i < CHANNELS; i++)
        if (chan[i].pos && chan[i].lump == chan[c].lump) return;
    W_ReleaseLumpNum(chan[c].lump);
}

static void mix_channel(int c, int *acc, int n)
{
    const byte *p = chan[c].pos;
    unsigned int frac = chan[c].frac, step = chan[c].step;
    unsigned int left_over = (unsigned int)(chan[c].end - p);       /* > 0; far below 65536 per block */
    int left = chan[c].left, right = chan[c].right, *stop;
    int last = 0;

    if (step * (unsigned int)n + frac >= left_over << 16 && left_over < 0x10000) {
        n = (int)(((left_over << 16) - frac + step - 1) / step);
        last = 1;
    }
    for (stop = acc + 2 * n; acc != stop; acc += 2) {
        int s = *p - 128;
        acc[0] += s * left;
        acc[1] += s * right;
        frac += step;
        p += frac >> 16;
        frac &= 0xffff;
    }
    chan[c].pos = p;
    chan[c].frac = frac;
    if (last) channel_stop(c);
}

void n2d_sound_pump(void)
{
    static int acc[2 * BLOCK];
    static short out[2 * BLOCK];
    int queued, want, i, n;

    if (!active) return;
    queued = n2d_audio_queued();
    if (queued < 0) return;
    for (want = LATENCY - queued; want > 0; want -= n) {
        n = want < BLOCK ? want : BLOCK;
        memset(acc, 0, sizeof acc);
        for (i = 0; i < CHANNELS; i++)
            if (chan[i].pos) mix_channel(i, acc, n);
        n2d_music_mix(acc, n);
        for (i = 0; i < 2 * n; i++) out[i] = (short)limit(acc[i]);
        for (i = 0; i < 2 * n; i += 2) n2d_sound_audible += (out[i] | out[i + 1]) != 0;
        n2d_sound_frames += (unsigned int)n;
        n2d_sound_lost += (unsigned int)(n - n2d_audio_write(out, n));
    }
}

static boolean snd_init(boolean use_sfx_prefix)
{
    prefix = use_sfx_prefix;
    active = n2d_audio_open(RATE) != 0;
    return active;
}

static void snd_shutdown(void)
{
    if (active) n2d_audio_close();
    active = false;
}

static int snd_lump(sfxinfo_t *sfx)
{
    char name[9];
    if (sfx->link) sfx = sfx->link;
    M_snprintf(name, sizeof name, "%s%s", prefix ? "ds" : "", DEH_String(sfx->name));
    return W_CheckNumForName(name);
}

static void snd_params(int c, int vol, int sep)
{
    if (c < 0 || c >= CHANNELS) return;
    /* full volume on both sides in the middle, fading on the far side */
    chan[c].left = sep <= 127 ? vol : vol * (254 - sep) / 127;
    chan[c].right = sep >= 127 ? vol : vol * sep / 127;
}

static int snd_start(sfxinfo_t *sfx, int c, int vol, int sep)
{
    const byte *d;
    unsigned int size, rate, length;

    if (c < 0 || c >= CHANNELS || sfx->lumpnum < 0) return -1;
    channel_stop(c);
    size = (unsigned int)W_LumpLength((unsigned int)sfx->lumpnum);
    if (size < 8 + 2 * PAD) return -1;
    d = W_CacheLumpNum(sfx->lumpnum, PU_STATIC);
    rate = d[2] | (unsigned int)d[3] << 8;
    length = d[4] | (unsigned int)d[5] << 8 | (unsigned int)d[6] << 16 | (unsigned int)d[7] << 24;
    chan[c].lump = sfx->lumpnum;
    chan[c].pos = d + 8 + PAD;
    if (d[0] != 3 || d[1] != 0 || length > size - 8 || length <= 2 * PAD || rate == 0) {
        channel_stop(c);
        return -1;
    }
    chan[c].end = d + 8 + length - PAD;
    chan[c].frac = 0;
    chan[c].step = (rate << 16) / RATE;
    snd_params(c, vol, sep);
    return c;
}

static void snd_stop(int c)
{
    if (c >= 0 && c < CHANNELS) channel_stop(c);
}

static boolean snd_playing(int c) { return c >= 0 && c < CHANNELS && chan[c].pos != NULL; }

static snddevice_t sfx_devices[] = {
    SNDDEVICE_SB, SNDDEVICE_PAS, SNDDEVICE_GUS, SNDDEVICE_WAVEBLASTER, SNDDEVICE_SOUNDCANVAS, SNDDEVICE_AWE32
};

sound_module_t DG_sound_module = {
    sfx_devices, arrlen(sfx_devices), snd_init, snd_shutdown, snd_lump, n2d_sound_pump,
    snd_params, snd_start, snd_stop, snd_playing, NULL
};

/* ---- music ---- */

/* The game has one song at a time; its data stays in memory until it is unregistered. */
static const byte *mus_data;
static unsigned int mus_size;

static boolean mus_init(void)
{
    n2d_music_init(RATE);
    return true;
}
static void mus_pause(void) { n2d_music_pause(1); }
static void mus_resume(void) { n2d_music_pause(0); }
static void *mus_register(void *data, int len)
{
    mus_data = data;
    mus_size = (unsigned int)len;
    return data;
}
static void mus_unregister(void *h)
{
    (void)h;
    n2d_music_stop();
    mus_data = NULL;
}
static void mus_play(void *h, boolean looping)
{
    (void)h;
    if (mus_data) n2d_music_start(mus_data, mus_size, looping);
}
static boolean mus_playing(void) { return n2d_music_playing() != 0; }

music_module_t DG_music_module = {
    sfx_devices, arrlen(sfx_devices), mus_init, n2d_music_stop, n2d_music_volume, mus_pause, mus_resume,
    mus_register, mus_unregister, mus_play, n2d_music_stop, mus_playing, NULL
};
