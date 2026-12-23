/* Music: a MIDI file player and a synthesizer, both in integer arithmetic once
 * the tables exist.
 *
 * Time goes in steps of STEP output frames (3 ms). At each step the player
 * hands over the events that are due and every voice gets a new envelope level;
 * inside a step the level moves in a straight line, so there are no clicks.
 *
 * A melodic voice reads one period of a waveform made from a few harmonics,
 * with a second, duller copy for high notes that would alias. The 128 programs
 * of General MIDI share the 16 sounds of `patches`, one for each family of
 * eight. Percussion is made of a falling sine, of noise, or of both. */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "n2d_music.h"

#define STEP 64
#define VOICES 24
#define TRACKS 32
#define WAVE_BITS 10
#define WAVE_SIZE (1 << WAVE_BITS)
#define DRUMS 9                         /* the percussion channel */
#define FULL (1 << 20)                  /* envelope at its peak */

/* ---- sounds ---- */

enum { W_SINE, W_SOFT, W_WARM, W_BRIGHT, W_HOLLOW, W_HARSH, WAVES };

static const unsigned char harmonics[WAVES][12] = {     /* relative strength */
    { 100 },
    { 100, 25, 10 },
    { 100, 55, 30, 15, 8 },
    { 100, 60, 45, 32, 25, 20, 15, 12, 9, 6 },
    { 100, 4, 45, 3, 26, 2, 16, 1, 9 },
    { 100, 85, 80, 60, 62, 45, 48, 35, 32, 26, 22, 18 }
};

struct patch {
    unsigned char wave;
    unsigned char gain;                 /* 0..127 */
    unsigned char sustain;              /* level held after the decay, 0..127 */
    unsigned short attack, decay, release;      /* ms: length, half-life, half-life */
};

static const struct patch patches[16] = {
    { W_WARM,   110,   0,   3, 450,  60 },      /* piano */
    { W_SOFT,   110,   0,   2, 300, 120 },      /* bells, mallets */
    { W_HOLLOW,  80, 110,  10, 200,  30 },      /* organ */
    { W_BRIGHT,  85,   0,   3, 500,  50 },      /* guitar; 29..31 are distorted, see note_on */
    { W_WARM,   127,  40,   4, 350,  40 },      /* bass */
    { W_BRIGHT,  70, 105,  60, 300,  90 },      /* solo strings */
    { W_BRIGHT,  65, 110,  90, 300, 160 },      /* ensembles, voices */
    { W_BRIGHT,  85,  95,  25, 200,  50 },      /* brass */
    { W_HOLLOW,  75, 100,  25, 200,  50 },      /* reeds */
    { W_SOFT,    95, 110,  35, 200,  60 },      /* pipes */
    { W_HARSH,   60, 100,   5, 200,  50 },      /* leads */
    { W_WARM,    80, 110, 180, 400, 300 },      /* pads */
    { W_SOFT,    85,  70,  80, 500, 250 },      /* effects */
    { W_BRIGHT,  85,   0,   3, 250,  60 },      /* plucked, other traditions */
    { W_SOFT,   110,   0,   2, 120,  60 },      /* tuned percussion */
    { W_SOFT,    60,  60, 100, 400, 200 }       /* sound effects */
};
static const struct patch distorted = { W_HARSH, 62, 90, 4, 400, 40 };

struct drum {
    unsigned char first, last;          /* notes */
    unsigned short hz;                  /* sine; 0 = none */
    unsigned char hz_per_note;
    unsigned char fall;                 /* each step takes 1/2^fall of the pitch; 0 = steady */
    unsigned char tone, tone_ms;        /* gain, half-life */
    unsigned char noise, noise_ms;
    unsigned char hiss;                 /* only the high part of the noise */
};

static const struct drum drums[] = {
    { 35, 36, 170, 0, 4, 127, 55,  30,   4, 0 },        /* bass drum */
    { 38, 38, 190, 0, 7,  60, 35,  90,  50, 0 },        /* snare */
    { 40, 40, 220, 0, 7,  60, 30,  95,  40, 0 },
    { 39, 39,   0, 0, 0,   0,  0,  90,  28, 0 },        /* clap */
    { 41, 50,  95, 9, 6, 110, 90,  15,  10, 0 },        /* toms; the hats and the crash among them are below */
    { 51, 51, 900, 0, 0,  12, 90,  40, 130, 1 },        /* ride */
    { 53, 53, 990, 0, 0,  35, 90,  25,  90, 1 },
    { 59, 59, 900, 0, 0,  12, 90,  40, 130, 1 },
    { 52, 57,   0, 0, 0,   0,  0,  80, 220, 1 },        /* crashes, splash */
    { 69, 70,   0, 0, 0,   0,  0,  45,  16, 1 },        /* cabasa, maracas */
    { 82, 82,   0, 0, 0,   0,  0,  45,  20, 1 },        /* shaker */
    { 60, 68, 260, 25, 7, 80, 45,  10,   5, 0 },        /* bongos, congas, timbales */
    {  0, 127, 500, 6, 0, 45, 20,  20,   6, 0 }         /* everything else: a short knock */
};
static const struct drum hat = { 42, 44, 0, 0, 0, 0, 0, 50, 14, 1 }, open_hat = { 46, 46, 0, 0, 0, 0, 0, 50, 90, 1 },
    crash = { 49, 49, 0, 0, 0, 0, 0, 80, 250, 1 };

/* ---- state ---- */

struct channel {
    unsigned char program, volume, expression, pan, pedal, bend_range;
    unsigned char rpn_high, rpn_low;
    int bend;                           /* -8192..8191 */
};

enum { FREE, ATTACK, HOLD, RELEASE };

struct voice {
    unsigned char state, channel, note, velocity;
    unsigned char noise, hiss, fall, held;      /* held: released, but the pedal is down */
    const short *wave;
    uint32_t phase, step;
    int level, sustain, attack, decay, release; /* FULL scale; decay and release are factors, 16 bits */
    int gain;
    int left, right, dleft, dright;     /* 16.12, inside the step */
    int last;                           /* noise */
};

struct track {
    const unsigned char *p, *end;       /* p = NULL: finished */
    uint32_t due;                       /* tick of the event at p */
    unsigned char status;
};

static short waves[WAVES][2][WAVE_SIZE];
static uint32_t note_step[129];         /* phase per frame, a turn = 2^32 */
static int out_rate;
static struct channel channels[16];
static struct voice voices[VOICES];
static struct track tracks[TRACKS];
static int ntracks;
static const unsigned char *song;
static unsigned int song_size;
static int looping, paused, volume = 64, left_in_step;
static unsigned int division;
static uint32_t tick, tick_frac, tick_step;     /* tick_step: 16.16 for a step of STEP frames */
static uint32_t noise_state = 1;

/* ---- tables ---- */

static void make_wave(short *out, const short *sine, const unsigned char *h, int count)
{
    static int sum[WAVE_SIZE];
    int i, k, peak = 0;

    for (i = 0; i < WAVE_SIZE; i++) {
        sum[i] = 0;
        for (k = 0; k < count; k++) sum[i] += h[k] * sine[(i * (k + 1)) & (WAVE_SIZE - 1)];
        if (sum[i] > peak) peak = sum[i];               /* the waves are symmetrical */
    }
    for (i = 0; i < WAVE_SIZE; i++) out[i] = (short)(sum[i] / (peak / 32000 + 1));
}

/* What is left of a level after one step, for a half-life in ms; 16 bits. */
static int factor(int ms)
{
    return (int)(65536 * pow(0.5, STEP * 1000.0 / out_rate / ms));
}

static int factors[501];                /* by half-life, filled on demand */

static int decay_factor(int ms)
{
    if (ms > 500) ms = 500;
    if (!factors[ms]) factors[ms] = factor(ms);
    return factors[ms];
}

void n2d_music_init(int rate)
{
    static short sine[WAVE_SIZE];
    int i;
    out_rate = rate;
    memset(factors, 0, sizeof factors);
    for (i = 0; i < WAVE_SIZE; i++) sine[i] = (short)(32000 * sin(6.283185307179586 / WAVE_SIZE * i));
    for (i = 0; i < WAVES; i++) {
        make_wave(waves[i][0], sine, harmonics[i], 12);
        make_wave(waves[i][1], sine, harmonics[i], 3);
    }
    for (i = 0; i < 129; i++) note_step[i] = (uint32_t)(440 * pow(2, (i - 69) / 12.0) / rate * 4294967296.0);
}

/* ---- voices ---- */

/* level * factor / 65536 without overflow: level <= 2^20 */
static int scale(int level, int f) { return (int)((uint32_t)(level >> 5) * (uint32_t)f >> 11); }

static uint32_t pitch(const struct voice *v)
{
    const struct channel *c = &channels[v->channel];
    int p = v->note * 256 + c->bend * c->bend_range / 32;
    uint32_t a, b;
    if (p < 0) p = 0;
    if (p > 127 * 256) p = 127 * 256;
    a = note_step[p >> 8];
    b = note_step[(p >> 8) + 1];
    return a + ((b - a) >> 8) * (uint32_t)(p & 255);
}

static struct voice *new_voice(int channel, int note, int velocity)
{
    struct voice *v, *best = voices;
    int least = 0x7fffffff;
    for (v = voices; v < voices + VOICES; v++) {
        int worth = v->state == FREE ? -1 : v->state == ATTACK ? FULL : v->state == RELEASE ? v->level >> 4 : v->level;
        if (worth < least) {
            least = worth;
            best = v;
        }
    }
    memset(best, 0, sizeof *best);
    best->channel = (unsigned char)channel;
    best->note = (unsigned char)note;
    best->velocity = (unsigned char)velocity;
    best->state = ATTACK;
    return best;
}

static void drum_part(int note, int velocity, int gain, int ms, uint32_t step, const struct drum *d)
{
    struct voice *v = new_voice(DRUMS, note, velocity);
    v->gain = gain;
    v->attack = FULL;
    v->decay = v->release = decay_factor(ms);
    v->wave = waves[W_SINE][0];
    v->step = step;
    v->fall = step ? d->fall : 0;
    v->noise = !step;
    v->hiss = d->hiss;
}

static void drum_on(int note, int velocity)
{
    const struct drum *d = drums;
    if (note == 42 || note == 44) d = &hat;
    else if (note == 46) d = &open_hat;
    else if (note == 49) d = &crash;
    else while (note < d->first || note > d->last) d++;
    if (d->tone) {
        uint32_t hz = d->hz + (uint32_t)((note - d->first) * d->hz_per_note);
        drum_part(note, velocity, d->tone, d->tone_ms, hz * (0xffffffffu / (uint32_t)out_rate), d);
    }
    if (d->noise) drum_part(note, velocity, d->noise, d->noise_ms, 0, d);
}

static void note_off(int channel, int note)
{
    struct voice *v;
    if (channel == DRUMS) return;       /* they end by themselves */
    for (v = voices; v < voices + VOICES; v++) {
        if (v->channel != channel || v->note != note || (v->state != ATTACK && v->state != HOLD)) continue;
        if (channels[channel].pedal) v->held = 1;
        else v->state = RELEASE;
    }
}

static void note_on(int channel, int note, int velocity)
{
    const struct channel *c = &channels[channel];
    const struct patch *p = &patches[c->program >> 3];
    struct voice *v;

    if (channel == DRUMS) {
        drum_on(note, velocity);
        return;
    }
    for (v = voices; v < voices + VOICES; v++)  /* the same key again */
        if (v->state != FREE && v->channel == channel && v->note == note) v->state = RELEASE;
    if (c->program >= 29 && c->program <= 31) p = &distorted;
    v = new_voice(channel, note, velocity);
    v->wave = waves[p->wave][note > 76];
    v->gain = p->gain;
    v->sustain = FULL / 127 * p->sustain;
    v->attack = FULL / (p->attack * out_rate / (STEP * 1000) + 1);
    v->decay = decay_factor(p->decay);
    v->release = decay_factor(p->release);
    v->step = pitch(v);
}

/* One step of the envelope; then the straight line towards the new loudness. */
static void voice_step(struct voice *v)
{
    const struct channel *c = &channels[v->channel];
    int loud, l, r;

    if (v->state == ATTACK) {
        v->level += v->attack;
        if (v->level >= FULL) {
            v->level = FULL;
            v->state = HOLD;
        }
    } else if (v->state == HOLD) {
        v->level = v->sustain + scale(v->level - v->sustain, v->decay);
    } else {
        v->level = scale(v->level, v->release);
    }
    if (v->fall) v->step -= v->step >> v->fall;
    if (v->state != ATTACK && v->level < FULL / 512) {
        v->level = 0;
        if (v->left < 4096 && v->right < 4096) {
            v->state = FREE;
            return;
        }
    }
    /* 127 * 127 * 127 * 127 fits; the square of the velocity spreads soft and loud */
    loud = v->velocity * v->velocity * v->gain / 127 * c->volume / 127 * c->expression / 127;
    loud = loud * volume / 127;                         /* 0..16129 */
    loud = (loud >> 2) * (v->level >> 10);              /* 12 bits of fraction, a quarter of 16129 */
    l = c->pan <= 64 ? loud : (loud >> 6) * (127 - c->pan);
    r = c->pan >= 64 ? loud : (loud >> 6) * c->pan;
    v->dleft = (l * 4 - v->left) / STEP;
    v->dright = (r * 4 - v->right) / STEP;
}

static void voice_mix(struct voice *v, int *acc, int n)
{
    int left = v->left, right = v->right, dleft = v->dleft, dright = v->dright, *stop = acc + 2 * n;

    if (v->noise) {
        uint32_t x = noise_state;
        int last = v->last;
        for (; acc != stop; acc += 2) {
            int s, white;
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            white = (int)(x >> 17) - 16384;
            s = v->hiss ? white - last : white + last;
            last = white;
            acc[0] += s * (left >> 12) >> 15;
            acc[1] += s * (right >> 12) >> 15;
            left += dleft;
            right += dright;
        }
        noise_state = x;
        v->last = last;
    } else {
        const short *wave = v->wave;
        uint32_t phase = v->phase, step = v->step;
        for (; acc != stop; acc += 2) {
            int s = wave[phase >> (32 - WAVE_BITS)];
            phase += step;
            acc[0] += s * (left >> 12) >> 15;
            acc[1] += s * (right >> 12) >> 15;
            left += dleft;
            right += dright;
        }
        v->phase = phase;
    }
    v->left = left;
    v->right = right;
}

/* ---- the MIDI file ---- */

static uint32_t big(const unsigned char *p, int n)
{
    uint32_t v = 0;
    while (n--) v = v << 8 | *p++;
    return v;
}

/* A number of variable length; the track ends if it is cut short. */
static uint32_t number(struct track *t)
{
    uint32_t v = 0;
    int i;
    for (i = 0; i < 4 && t->p && t->p < t->end; i++) {
        unsigned char b = *t->p++;
        v = v << 7 | (b & 0x7f);
        if (!(b & 0x80)) return v;
    }
    t->p = NULL;
    return 0;
}

static void set_tempo(uint32_t us_per_quarter)
{
    if (us_per_quarter < 1000) us_per_quarter = 1000;
    tick_step = (uint32_t)(((uint64_t)STEP * 1000000 * division << 16) / ((uint64_t)us_per_quarter * (uint32_t)out_rate));
}

static void control(int channel, int number_, int value)
{
    struct channel *c = &channels[channel];
    struct voice *v;
    switch (number_) {
    case 6:
        if (c->rpn_high == 0 && c->rpn_low == 0) c->bend_range = (unsigned char)(value > 24 ? 24 : value);
        break;
    case 7: c->volume = (unsigned char)value; break;
    case 10: c->pan = (unsigned char)value; break;
    case 11: c->expression = (unsigned char)value; break;
    case 64:
        c->pedal = value >= 64;
        if (c->pedal) break;
        for (v = voices; v < voices + VOICES; v++)
            if (v->state != FREE && v->channel == channel && v->held) v->state = RELEASE;
        break;
    case 98: case 99: c->rpn_high = 127; break;
    case 100: c->rpn_low = (unsigned char)value; break;
    case 101: c->rpn_high = (unsigned char)value; break;
    case 120: case 123:
        for (v = voices; v < voices + VOICES; v++)
            if (v->state != FREE && v->channel == channel) v->state = RELEASE;
        break;
    case 121:
        c->expression = 127;
        c->pedal = 0;
        c->bend = 0;
        break;
    default: break;
    }
}

static void event(struct track *t)
{
    int status, channel, a, b = 0, size;
    struct voice *v;

    if (t->p >= t->end) {
        t->p = NULL;
        return;
    }
    if (*t->p >= 0xf0) {                /* meta event or system exclusive */
        int type = 0;
        uint32_t len;
        if (*t->p++ == 0xff) {
            if (t->p >= t->end) {
                t->p = NULL;
                return;
            }
            type = *t->p++;
        }
        len = number(t);
        if (!t->p || type == 0x2f || len > (uint32_t)(t->end - t->p)) {
            t->p = NULL;
            return;
        }
        if (type == 0x51 && len == 3) set_tempo(big(t->p, 3));
        t->p += len;
        return;
    }
    if (*t->p & 0x80) t->status = *t->p++;
    status = t->status >> 4;
    channel = t->status & 15;
    size = status == 0xc || status == 0xd ? 1 : 2;
    if (!t->status || t->end - t->p < size) {
        t->p = NULL;
        return;
    }
    a = t->p[0] & 0x7f;
    if (size == 2) b = t->p[1] & 0x7f;
    t->p += size;
    switch (status) {
    case 0x8: note_off(channel, a); break;
    case 0x9:
        if (b) note_on(channel, a, b);
        else note_off(channel, a);
        break;
    case 0xb: control(channel, a, b); break;
    case 0xc: channels[channel].program = (unsigned char)a; break;
    case 0xe:
        channels[channel].bend = (b << 7 | a) - 8192;
        for (v = voices; v < voices + VOICES; v++)
            if (v->state != FREE && v->channel == channel && channel != DRUMS) v->step = pitch(v);
        break;
    default: break;
    }
}

static void rewind_song(void)
{
    const unsigned char *p = song + 8 + big(song + 4, 4), *end = song + song_size;
    int i;

    for (i = 0; i < 16; i++) {
        memset(&channels[i], 0, sizeof channels[i]);
        channels[i].volume = 100;
        channels[i].expression = 127;
        channels[i].pan = 64;
        channels[i].bend_range = 2;
        channels[i].rpn_high = 127;
    }
    tick = tick_frac = 0;
    set_tempo(500000);
    for (ntracks = 0; ntracks < TRACKS && end - p >= 8;) {
        uint32_t len = big(p + 4, 4);
        struct track *t = &tracks[ntracks];
        if (len > (uint32_t)(end - p) - 8) len = (uint32_t)(end - p) - 8;
        if (!memcmp(p, "MTrk", 4)) {
            t->p = p + 8;
            t->end = t->p + len;
            t->status = 0;
            t->due = number(t);
            ntracks++;
        }
        p += 8 + len;
    }
}

static void song_step(void)
{
    int i, busy = 0;

    for (i = 0; i < ntracks; i++) {
        struct track *t = &tracks[i];
        while (t->p && t->due <= tick) {
            event(t);
            if (t->p) t->due += number(t);
        }
        busy |= t->p != NULL;
    }
    tick_frac += tick_step;
    tick += tick_frac >> 16;
    tick_frac &= 0xffff;
    if (busy) return;
    for (i = 0; i < VOICES; i++)
        if (voices[i].state != FREE) voices[i].state = RELEASE;
    if (looping) rewind_song();
    else song = NULL;
}

/* ---- interface ---- */

int n2d_music_start(const unsigned char *data, unsigned int size, int loop)
{
    uint32_t header;
    n2d_music_stop();
    if (size < 14 || memcmp(data, "MThd", 4)) return 0;
    header = big(data + 4, 4);
    division = big(data + 12, 2);
    if (header < 6 || header > size - 8 || division == 0 || division >= 0x8000) return 0;
    song = data;
    song_size = size;
    looping = loop;
    paused = 0;
    rewind_song();
    return 1;
}

void n2d_music_stop(void)
{
    song = NULL;
    memset(voices, 0, sizeof voices);
}

void n2d_music_pause(int on) { paused = on; }
void n2d_music_volume(int v) { volume = v < 0 ? 0 : v > 127 ? 127 : v; }
int n2d_music_playing(void) { return song != NULL; }

void n2d_music_mix(int *acc, int n)
{
    struct voice *v;
    int part;

    if (paused) return;
    for (; n > 0; n -= part, acc += 2 * part) {
        if (left_in_step == 0) {
            left_in_step = STEP;
            if (song) song_step();
            for (v = voices; v < voices + VOICES; v++)
                if (v->state != FREE) voice_step(v);
        }
        part = n < left_in_step ? n : left_in_step;
        left_in_step -= part;
        if (volume == 0) continue;
        for (v = voices; v < voices + VOICES; v++)
            if (v->state != FREE) voice_mix(v, acc, part);
    }
}
