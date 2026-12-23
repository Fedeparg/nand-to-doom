/* The mixer (n2d_sound.c) and the audio device below it. */
#ifndef DOOM_N2D_SOUND_H
#define DOOM_N2D_SOUND_H

/* Keep the device queue filled; cheap when there is nothing to do. Called on
 * every presented frame, so that sound goes on during screen wipes. */
void n2d_sound_pump(void);

/* Device, provided by the platform. Frames are signed 16-bit left, right. */
int n2d_audio_open(int rate);       /* 0 = no sound */
int n2d_audio_queued(void);         /* frames not played yet, < 0 = error */
void n2d_audio_write(const short *frames, int n);
void n2d_audio_close(void);

#endif
