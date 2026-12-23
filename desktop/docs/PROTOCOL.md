# The desktop

One server (`/bin/desktop`, sources in `wm/`) owns `/dev/fb0` and `/dev/input`. Programs draw their
windows themselves, into memory that they share with the server, and tell it what has changed; the
server puts the visible parts on the screen, with frames, the panel and the pointer.

    program ── local socket "n2wm": messages, descriptors of shared memory ──> server ──> /dev/fb0
            <── keys, mouse, sizes ───────────────────────────────────────────        <── /dev/input

| directory | |
|---|---|
| `wm/` | the server: `main.c` programs, input, focus; `comp.c` painting; `panel.c` panel, menu, wallpaper; `dev.c` the hardware |
| `lib/` | what programs use: drawing, fonts, the connection, the toolkit (`ui.h`), and the terminal (`vt.h`) and text buffer (`buf.h`, `doc.h`) |
| `web/` | the browser's parts: URLs, HTTP, inflate, pictures, HTML, CSS, layout |
| `apps/` | one program per file |
| `font/` | `mkfont.c` draws the fonts, on the build machine |

## Messages

A message is eight 32-bit words (`struct wmsg`: type, window, a to e, length of what follows) and
then that many bytes, at most 1 MiB. The types and their fields are in `lib/wmproto.h`. Both sides use
sockets that do not block and keep what does not fit. The server never waits for a program: one that
does not read its messages loses the connection once too much is waiting, one that talks nonsense at once.

A window's buffer is `shm_create` memory of width x height 32-bit pixels, 0x00RRGGBB, without gaps.
The program sends the descriptor on the socket (`sendfd`) before the message that names it:

1. `C_CREATE` with a size, flags and the title; the window appears. No window is larger than 4096 pixels
   either way: a program that asks for more loses the connection.
2. The program draws and sends `C_DAMAGE` with the rectangle. Nothing else is copied or painted.
3. When the user has pulled the frame, `S_RESIZE` has the size wanted. The program makes a buffer of
   that size, draws, sends the descriptor and `C_BUFFER`. Meanwhile the old picture stays.
4. `S_CLOSE` is a request; the program decides, and sends `C_DESTROY` or just ends.

**Keys** arrive with the USB usage and, according to the keyboard layout of the server, the character
that they make (0 if none). If the host knows the user's own layout and says what a key types
(`N2D_EV_KEY_TEXT`, docs/contracts/MACHINE.md), as the web page does, that wins over the server's layout, and
the modifiers that only chose the character are left out. The server keeps Alt+Tab and Alt+F4 for itself.
**The clipboard** is text (UTF-8) that the server keeps: `C_CLIP_SET`, `C_CLIP_GET`.
**The whole screen**: `C_TAKEOVER` is for programs that know nothing of windows. After `S_TAKEOVER` the
server uses neither the screen nor the input until the connection closes. `/bin/takeover PROGRAM` does
that around any program; the menu uses it for Doom.

## Painting

The server collects damaged rectangles, and at most 60 times a second paints them: from the window at
the top down, each takes the parts that it covers out of what is still to be painted, so every pixel is written
at all. `FB_PRESENT` then shows the frame. Without damage and input the server sleeps in `poll`.

## Tests, and controlling the desktop

`wmctl` sends commands: `dump`, `shot FILE.ppm`, `stats` (frames, pixels and time since the last
`stats`), `layout us|es`, `run PROGRAM`, `close TITLE`, `repaint`, `quit`.

`wmctl dump` describes the screen in words, one thing per line: kind, text, place, size, flags. For
that the server asks each window (`S_DESCRIBE`), and the toolkit answers for its widgets. Places in a
window are relative to it.

    screen 1024 768 pointer 512 384
    window "Terminal" 74 74 742 440 focused
      line "$ ls" 4 4 720 16

`make check` runs the same sources on the build machine with sanitizers, on a simulated screen
(`tests/desktop/host.py`; `tests/desktop/host/` replaces the kernel's parts). `make test` also boots
them on our kernel in the emulator (`tests/desktop/run`).

## Starting

`/etc/rc` starts the desktop if there is a file `/etc/start-desktop`; otherwise type `desktop &` on the
console. Settings, menu and programs to start are in `/etc/desktop.conf`.
