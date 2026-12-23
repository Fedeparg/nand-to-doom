/* A small synthesizer for the songs of the WAD (standard MIDI files). It knows
 * nothing about the game or the device, so tests can drive it alone. */
#ifndef DOOM_N2D_MUSIC_H
#define DOOM_N2D_MUSIC_H

void n2d_music_init(int rate);
/* 0 = not a MIDI file. The data stays in use until the song is stopped. */
int n2d_music_start(const unsigned char *data, unsigned int size, int loop);
void n2d_music_stop(void);
void n2d_music_pause(int on);
void n2d_music_volume(int v);           /* 0..127 */
int n2d_music_playing(void);
/* Add n stereo frames, in units of a 16-bit sample, to acc. */
void n2d_music_mix(int *acc, int n);

#endif
