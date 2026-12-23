/* The protocol between programs and the window server (desktop/docs/PROTOCOL.md).
 * A message is eight 32-bit words, then len bytes. Both ends run on the same
 * machine, so words are in its byte order. */
#ifndef WMPROTO_H
#define WMPROTO_H

#include <stdint.h>

#define WM_SOCKET "n2wm"                /* name of the local socket, unless N2D_DISPLAY says otherwise */
#define WM_MAX_PAYLOAD (1 << 20)

struct wmsg {
    int32_t type, win;
    int32_t a, b, c, d, e;
    int32_t len;                        /* bytes that follow */
};

/* Program to server. win is chosen by the program (any number but 0, unique within its connection). */
enum {
    C_CREATE = 1,       /* a, b = size; c = WIN_* flags; d, e = smallest size; payload = title. A shared memory
                           descriptor with a * b pixels was sent before */
    C_BUFFER,           /* a, b = new size; descriptor sent before. The answer to S_RESIZE */
    C_DAMAGE,           /* a, b, c, d = x, y, w, h: this part of the buffer has changed */
    C_TITLE,            /* payload = title */
    C_DESTROY,
    C_CLIP_SET,         /* payload = text to keep */
    C_CLIP_GET,         /* answered by S_CLIP */
    C_TAKEOVER,         /* the program wants the screen and the input devices for itself; S_TAKEOVER says go.
                           Until the connection closes, the server touches neither */
    C_DESCRIBE,         /* payload = the text asked for by S_DESCRIBE; a = its serial */
    C_COMMAND           /* payload = command line, see the server's command(); answered by S_TEXT */
};

/* Server to program */
enum {
    S_KEY = 1,          /* a = USB HID usage, b = character or 0, c = MOD_*, d = 1 down, 0 up, 2 repeat */
    S_MOUSE,            /* a, b = position in the window; c = M_*; d = button, or wheel steps; e = MOD_* */
    S_FOCUS,            /* a = 1 has the keyboard now, 0 lost it */
    S_RESIZE,           /* a, b = wanted size: draw a buffer of that size and send C_BUFFER */
    S_CLOSE,            /* the user wants the window closed */
    S_CLIP,             /* payload = text */
    S_TAKEOVER,
    S_DESCRIBE,         /* a = serial: send C_DESCRIBE with the window's contents in words */
    S_TEXT              /* payload; a = 1 if this is the last piece */
};

enum { M_MOVE, M_DOWN, M_UP, M_WHEEL, M_LEAVE };    /* M_MOVE also without buttons */

enum { WIN_FIXED = 1,       /* cannot be resized */
       WIN_FULLSCREEN = 2   /* covers everything, without frame; the buffer is centred */ };

/* ---- buffered connection (conn.c), used by both ends ---- */

struct conn {
    int fd;                             /* non-blocking */
    char *in, *out;
    int in_len, in_cap, out_len, out_cap;
    int used;                           /* bytes of in taken by the message last returned */
    char kept;                          /* the byte under the NUL that ends its payload */
    int dead;                           /* the other end is gone, or talks nonsense */
};

void conn_init(struct conn *c, int fd);
void conn_free(struct conn *c);
/* Queue a message and try to send. Never waits. */
void conn_send(struct conn *c, int type, int win, int a, int b, int x, int d, int e, const void *payload, int len);
void conn_flush(struct conn *c);        /* call when writable and out_len > 0 */
int conn_fill(struct conn *c);          /* read what there is; 0, or -1 when dead */
/* Next complete message, 1 or 0. *payload is NUL-terminated and valid until the next call. */
int conn_next(struct conn *c, struct wmsg *m, char **payload);

int wm_connect(void);                   /* socket connected to the server, or -1 */

#endif
