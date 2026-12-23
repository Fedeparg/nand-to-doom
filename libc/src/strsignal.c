#include <string.h>
#include <signal.h>

char *strsignal(int sig)
{
    static const char *const names[] = {
        "Unknown signal", "Hangup", "Interrupt", "Quit", "Illegal instruction",
        "Trace/breakpoint trap", "Aborted", "Bus error", "Floating point exception",
        "Killed", "User defined signal 1", "Segmentation fault",
        "User defined signal 2", "Broken pipe", "Alarm clock", "Terminated",
        "Unknown signal", "Child exited", "Continued", "Stopped (signal)", "Stopped",
        "Unknown signal", "Unknown signal", "Unknown signal", "Unknown signal",
        "Unknown signal", "Unknown signal", "Unknown signal", "Window changed"
    };
    int n = (int)(sizeof names / sizeof names[0]);

    return (char *)names[sig > 0 && sig < n ? sig : 0];
}
