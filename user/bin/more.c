/* more [file...]: a pager. Also installed as `less`: arrows, b and / work.
 * Keys come from the console, so it works at the end of a pipe. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include "util.h"

static struct vec lines;

static void load(FILE *f, int cols)
{
    struct buf b = { NULL, 0, 0 }, out = { NULL, 0, 0 };

    while (read_line(f, &b, NULL)) {
        size_t i;
        int col = 0;
        out.n = 0;
        buf_add(&out, "", 0);
        for (i = 0; i < b.n; i++) {
            unsigned char c = (unsigned char)b.p[i];
            int w = c == '\t' ? 8 - col % 8 : 1;
            if (col + w > cols) {           /* wrap long lines */
                vec_add(&lines, xstrdup(out.p));
                out.n = 0;
                out.p[0] = 0;
                col = 0;
                w = c == '\t' ? 8 : 1;
            }
            if (c == '\t') {
                int k;
                for (k = 0; k < w; k++)
                    buf_addc(&out, ' ');
            } else {
                buf_addc(&out, c < 32 || c == 127 ? '?' : c);
            }
            col += w;
        }
        vec_add(&lines, xstrdup(out.p));
    }
    buf_free(&b);
    buf_free(&out);
}

static int key(int tty)
{
    unsigned char c;
    ssize_t r;
    do
        r = read(tty, &c, 1);
    while (r < 0 && errno == EINTR);
    return r == 1 ? c : 'q';
}

int main(int argc, char **argv)
{
    int i = 1, status = 0, rows = 25, cols = 80, tty, top = 0, page, less;
    struct termios cooked, raw;
    struct winsize ws;
    char search[128] = "";

    progname = "more";
    less = argc && !strcmp(path_base(argv[0]), "less");
    do {
        FILE *f = open_input(i < argc ? argv[i] : "-");
        if (!f) {
            status = 1;
            continue;
        }
        if (!isatty(1)) {
            int c;
            while ((c = getc(f)) != EOF)
                putchar(c);
        } else {
            if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_row && ws.ws_col) {
                rows = ws.ws_row;
                cols = ws.ws_col;
            }
            load(f, cols);
        }
        close_input(f);
    } while (++i < argc);
    if (!isatty(1))
        return finish_output(status);
    tty = open("/dev/console", O_RDONLY);
    if (tty < 0)
        tty = open("/dev/tty", O_RDONLY);
    page = rows - 1;
    if (tty < 0 || (!less && lines.n <= page) || tcgetattr(tty, &cooked)) {
        for (i = 0; i < lines.n; i++)
            puts(lines.v[i]);
        return finish_output(status);
    }
    raw = cooked;
    raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(tty, TCSADRAIN, &raw);
    if (less)
        fputs("\033[H\033[2J", stdout);
    for (i = 0; i < page && i < lines.n; i++)
        puts(lines.v[i]);
    for (;;) {
        int at_end = top + page >= lines.n, c, step = 0, jump = -1;
        if (at_end && !less)
            break;
        if (at_end)
            fputs("\033[7m(END)\033[0m", stdout);
        else
            printf("\033[7m--More-- (%d%%)\033[0m", (top + page) * 100 / lines.n);
        fflush(stdout);
        c = key(tty);
        fputs("\r\033[K", stdout);
        if (c == 'q' || c == 'Q' || c == 3)
            break;
        if (c == 27 && key(tty) == '[') {
            c = key(tty);
            if (c == '5' || c == '6')
                key(tty);
            c = c == 'A' ? 'k' : c == 'B' ? 'j' : c == '5' ? 'b' : c == '6' ? ' ' : 0;
        }
        if (c == ' ' || c == 'f')
            step = page;
        else if (c == '\r' || c == '\n' || c == 'j')
            step = 1;
        else if (c == 'b' && less)
            jump = top - page;
        else if (c == 'k' && less)
            jump = top - 1;
        else if (c == 'g' && less)
            jump = 0;
        else if (c == 'G' && less)
            jump = lines.n - page;
        else if (c == '/' || c == 'n') {
            if (c == '/') {
                size_t n = 0;
                int k;
                putchar('/');
                fflush(stdout);
                while ((k = key(tty)) != '\r' && k != '\n' && k != 3 && k != 'q' + 256) {
                    if ((k == 8 || k == 127) && n) {
                        n--;
                        fputs("\b \b", stdout);
                    } else if (k >= 32 && n < sizeof search - 1) {
                        search[n++] = (char)k;
                        putchar(k);
                    }
                    fflush(stdout);
                }
                search[n] = 0;
                fputs("\r\033[K", stdout);
            }
            for (i = top + 1; *search && i < lines.n; i++)
                if (strstr(lines.v[i], search)) {
                    jump = i;
                    break;
                }
        }
        if (step) {
            for (i = 0; i < step && top + page < lines.n; i++, top++)
                puts(lines.v[top + page]);
        } else if (jump != -1 || c == 'k' || c == 'b') {
            if (jump > lines.n - page)
                jump = lines.n - page;
            top = jump < 0 ? 0 : jump;
            fputs("\033[H\033[2J", stdout);
            for (i = top; i < top + page && i < lines.n; i++)
                puts(lines.v[i]);
        }
    }
    tcsetattr(tty, TCSADRAIN, &cooked);
    return finish_output(status);
}
