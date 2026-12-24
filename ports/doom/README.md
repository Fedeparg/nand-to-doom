# Doom on N2D

[doomgeneric](https://github.com/ozkl/doomgeneric) running as an ordinary program of our system, with the
data of [Freedoom](https://freedoom.github.io) Phase 1.

| | Version | Licence | Where |
|---|---|---|---|
| doomgeneric | commit `e257a095…` | GPL-2.0-or-later | `third_party/doomgeneric`, fetched |
| Freedoom | 0.13.0, `freedoom1.wad` | BSD-3-Clause | `third_party/freedoom`, fetched |
| this directory | | GPL-2.0-or-later (`COPYING`): our code, but it patches doomgeneric and links with it | committed |

Neither third-party part is committed (`tools/third_party/fetch doomgeneric freedoom`). The built `doom` binary
contains GPL code: whoever distributes it must offer its source, that is doomgeneric at that commit plus this
directory. `make install` puts both licences next to the WAD.

## Building and running

    tools/heavy timeout 900 make -C ports/doom all        # the program, and the reference for the host
    tools/heavy timeout 900 make -C ports/doom install    # also into build/target-n2d/root (ROOTFS=)

`install` writes `bin/doom` and `usr/share/doom/freedoom1.wad` (28 MB). An image builder copies `build/target-n2d/root/.`
into the tree it gives to `mkfs.n2fs -d`, keeps a `/home` directory in it and makes the disk large enough:
`mkdisk -s` counts MiB, and the 16 of a plain system do not hold the WAD (the tests use 64). Then, in the shell of the system:

    doom                                   # title screen, menus, built-in demos
    doom -iwad /path/other.wad
    doom -warp 1 1 -skill 3                # straight into E1M1
    doom -timedemo demo1                   # benchmark; prints the frame rate

| Key | Action | | Key | Action |
|---|---|---|---|---|
| arrows | walk, turn | | Ctrl, left button | fire |
| `,` `.` | step sideways | | space | open, use |
| Alt | arrows step sideways | | Shift | run |
| 1–7 | weapons | | Tab | map |
| Esc | menu | | F2 / F3 / F10 | save / load / quit |

`-wasd` walks with W A S D. The mouse turns; `-mousewalk` makes it walk too. `-scale 2` uses 640×400 instead of
the native 320×200 (more work per frame; the page follows the video mode and stretches the picture). `-nosound` turns sound off. Settings
and saved games go to `/home/doom`.

## How it is put together

- `doomgeneric_n2d.c`: `/dev/fb0` (mapped, 32-bit pixels, `PRESENT`), `/dev/input` (USB HID usages), `/dev/audio`,
  `clock_gettime`/`nanosleep`, `main`. The game leaves a paletted 320×200 screen; the backend's single table lookup
  per pixel is the only conversion, and pixels that did not change are skipped.
- `n2d_sound.c`: mixer for the WAD's effects (11–44 kHz, 8 bits) into 22050 Hz stereo, 83 ms ahead, and the glue for the music.
- `n2d_music.c`: a MIDI file player and synthesizer of our own (24 voices: waveforms made of a few harmonics with an
  envelope, and percussion made of falling sines and noise). All of Freedoom's songs are MIDI files; songs in Doom's
  own MUS format stay silent. `-nomusic` turns it off.
- `n2d_check.c`: the `-check N` log compared by the tests, and `-stopat T`.
- `n2d_host.c`: the reference program: same game, same patches, x86-64, no display.
- `include/SDL_mixer.h`: empty; `i_sound.c` includes it when sound is on but uses nothing from it.
- Our files are N2D-C and are compiled with the strict flags. The game is C99 with a few GNU habits and is compiled
  with warnings off, `-fwrapv -fno-strict-aliasing`.

It links against `crt0.o`, `libc.a`, `libm.a` and `librt.a` only. `TOOLCHAIN=` (`mk/toolchain.mk`) selects the compiler and linker, ours or GNU's.

### Patches

| Patch | Why |
|---|---|
| `01-config-dir` | A place for settings and saved games other than the current directory |
| `02-defined-texture-reads` | Columns are drawn as if every texture were 128 pixels high. Shorter ones are read past their end, into whatever the heap has next: usually an allocation header with pointers. A few frames per demo then depended on addresses, even between two runs on the same host. The game now sees zeros there |
| `03-faster-pixel-loops` | Same pixels, fewer instructions: globals in local variables, loops unrolled by four |

### For a compiler without `__attribute__((packed))` (ours)

The game packs its on-disk structures only for GCC. Without it (checked on the host with UBSan: demos 1 and 4 give the
same log) the layouts are still right and the only misaligned pointer is to `maptexture_t` in `R_InitTextures`, of
which only 16-bit fields at even addresses are read, so nothing traps on this machine.

## Tests

`make check` compares demo 4 in the emulator's user mode, and tests the synthesizer on the host: pitch, all songs to
their end, damaged files. `tests/e2e/doom` plays the game in the browser page. `make test` runs `tests/doom/run`: all four demos of the WAD
on our kernel against the reference, every tic, then pictures, a game played from an input script with save and load,
and the speed. See that file.

### Speed

`-timedemo` draws every tic. On our kernel, with sound, at the machine's 100 MHz (one instruction per tick), built with
our compiler at `-O2`, as the demo is (`tests/doom/run`; machine time, so the same on any host):

| Demo | Frames | Frames per second | Instructions per frame |
|---|---|---|---|
| 1 (E1M6) | 7117 | 51.4 | 1.95 M |
| 2 (E2M4) | 7089 | 54.2 | 1.84 M |
| 3 (E3M9) | 6042 | 43.1 | 2.32 M |
| 4 (E4M6) | 3136 | 55.7 | 1.80 M |

The game's 35 frames per second need no more than 2.86 M. Built with GCC -O2 the same four took 1.80, 1.73, 2.12 and
1.72 M, measured earlier at 50 MHz, where they gave 23 to 29 frames per second; `cc/docs/PERF.md` compares the two
compilers. When the machine is too slow the game skips frames and keeps its 35 tics per second. In a profile of demo 4
(of the GCC build), wall columns take 21 %, the copy to the framebuffer 17 %, floors 13 %, sound 4 %, the kernel under 1 %.

## Known issues

- The music is a plain synthesizer, one sound for each family of eight instruments, and ignores MUS lumps.
- In a browser `Esc` opens the menu and also releases the mouse: click the screen to capture it again.
- `Ctrl`+`W` closes a browser tab: with `-wasd` in the browser, fire with the mouse.
- No networked games.
- `^C` on the console restores the video mode and ends the game without saving the settings.
