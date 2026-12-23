/* reset: put the console back into a sane state. */
#include <stdio.h>
#include <termios.h>

int main(void)
{
    struct termios t;

    if (!tcgetattr(0, &t)) {
        t.c_lflag |= ICANON | ECHO | ISIG;
        tcsetattr(0, TCSADRAIN, &t);
    }
    fputs("\033c", stdout);
    return fflush(stdout) != 0;
}
