/* Host test of the synthesizer (ports/doom/n2d_music.c), built with sanitizers by its `make check`:
 *   music WAD [NAME OUT.wav]
 * A scale of known notes must come out at the right pitch and time, every song
 * of the WAD must play to its end without clipping, and damaged files must do
 * no harm. With a NAME, one minute of that song is written as a WAV file. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../ports/doom/n2d_music.h"

#define RATE 22050
#define BLOCK 256

static int failed;
static unsigned char *wad;

static unsigned int little(const unsigned char *p)
{
    return p[0] | (unsigned int)p[1] << 8 | (unsigned int)p[2] << 16 | (unsigned int)p[3] << 24;
}

static void check(int ok, const char *what, double value)
{
    if (ok) return;
    printf("FAIL music: %s (%g)\n", what, value);
    failed = 1;
}

/* Frequency of a program's note, from the upward zero crossings of its sound */
static double pitch_of(int program, int note, int bend)
{
    unsigned char midi[] = {
        'M','T','h','d', 0,0,0,6, 0,0, 0,1, 0,96, 'M','T','r','k', 0,0,0,23,
        0, 0xc0, (unsigned char)program, 0, 0xe0, 0, (unsigned char)bend, 0, 0x90, (unsigned char)note, 100,
        0x81, 0x40, (unsigned char)note, 0,             /* running status; 192 ticks = 1 s */
        0, 0xff, 0x2f, 0, 0, 0
    };
    static int acc[2 * RATE * 3];
    int i, first = 0, last = 0, n = 0, before = 0;
    unsigned int size = sizeof midi;

    memset(acc, 0, sizeof acc);
    check(n2d_music_start(midi, size, 0), "a small file is refused", note);
    n2d_music_volume(127);
    n2d_music_mix(acc, RATE * 3);
    check(!n2d_music_playing(), "the song does not end", note);
    for (i = RATE / 8; i < RATE * 7 / 8; i++) {         /* organ: steady */
        if (before < 0 && acc[2 * i] >= 0) {
            if (!first) first = i;
            last = i;
            n++;
        }
        before = acc[2 * i];
    }
    for (i = RATE * 2; i < RATE * 3; i++) check(acc[2 * i] == 0, "sound long after the end", i);
    return (double)(n - 1) * RATE / (last - first);
}

static void put(FILE *f, unsigned int v, int bytes)
{
    while (bytes--) {
        putc((int)(v & 255), f);
        v >>= 8;
    }
}

static void write_wav(const unsigned char *data, unsigned int size, const char *path)
{
    static int acc[2 * RATE * 60];
    FILE *f = fopen(path, "wb");
    int i;
    if (!f) exit(2);
    n2d_music_start(data, size, 1);
    n2d_music_mix(acc, RATE * 60);
    fputs("RIFF", f); put(f, 36 + sizeof acc / 2, 4); fputs("WAVEfmt ", f); put(f, 16, 4);
    put(f, 1, 2); put(f, 2, 2); put(f, RATE, 4); put(f, RATE * 4, 4); put(f, 4, 2); put(f, 16, 2);
    fputs("data", f); put(f, sizeof acc / 2, 4);
    for (i = 0; i < 2 * RATE * 60; i++) put(f, (unsigned int)acc[i], 2);
    fclose(f);
}

int main(int argc, char **argv)
{
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    long size;
    unsigned int i, lumps, songs = 0;
    int k;
    double loud = 0, quiet = 1e9;

    if (!f) return 2;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    rewind(f);
    wad = malloc((size_t)size);
    if (!wad || fread(wad, 1, (size_t)size, f) != (size_t)size) return 2;
    fclose(f);
    n2d_music_init(RATE);

    for (k = 36; k <= 96; k += 5) {
        double want = 440 * pow(2, (k - 69) / 12.0), got = pitch_of(16, k, 64);
        check(fabs(got / want - 1) < 0.004, "pitch", got / want);
    }
    check(fabs(pitch_of(16, 57, 96) / (220 * pow(2, 1 / 12.0)) - 1) < 0.004, "half a bend is a semitone", 0);

    lumps = little(wad + 4);
    for (i = 0; i < lumps; i++) {
        const unsigned char *e = wad + little(wad + 8) + 16 * i, *data = wad + little(e);
        unsigned int len = little(e + 4), seconds = 0, clipped = 0, cut;
        double sum = 0;
        int acc[2 * BLOCK], peak = 0;
        long frames = 0;
        unsigned char *copy;

        if (memcmp(e + 8, "D_", 2)) continue;
        n2d_music_volume(127);
        check(n2d_music_start(data, len, 0), "a song is refused", i);
        while (n2d_music_playing() && seconds < 1200) {
            memset(acc, 0, sizeof acc);
            n2d_music_mix(acc, BLOCK);
            for (k = 0; k < 2 * BLOCK; k++) {
                if (abs(acc[k]) > peak) peak = abs(acc[k]);
                clipped += abs(acc[k]) > 32767;
                sum += (double)acc[k] * acc[k];
            }
            frames += BLOCK;
            seconds = (unsigned int)(frames / RATE);
        }
        sum = sqrt(sum / (2.0 * (double)frames));
        printf("%.8s %u s, level %.0f, peak %d\n", (const char *)e + 8, seconds, sum, peak);
        check(!n2d_music_playing(), "a song does not end", i);
        check(clipped == 0, "clipping", clipped);
        if (sum > loud) loud = sum;
        if (sum < quiet) quiet = sum;
        songs++;
        if (argc > 3 && !strncmp((const char *)e + 8, argv[2], 8)) write_wav(data, len, argv[3]);

        /* cut short and with bytes changed; exact allocations, so that a read past the end is caught */
        for (cut = 0; cut < 40; cut++) {
            unsigned int part = cut < 24 ? cut : len / 40 * cut;
            copy = malloc(part ? part : 1);
            if (!copy) return 2;
            memcpy(copy, data, part);
            for (k = 0; k < 20 && part > 22; k++) copy[14 + (unsigned int)rand() % (part - 14)] = (unsigned char)rand();
            if (n2d_music_start(copy, part, 1))
                for (k = 0; k < 200; k++) n2d_music_mix(acc, BLOCK);
            n2d_music_stop();
            free(copy);
        }
    }
    check(songs > 0, "no songs", 0);
    check(quiet > 100, "a song is almost silent", quiet);
    printf("%s music: %u songs, level %.0f to %.0f\n", failed ? "FAIL" : "PASS", songs, quiet, loud);
    return failed;
}
