#ifndef _SIGNAL_H
#define _SIGNAL_H
#define SIGABRT 6
#define SIGFPE 8
#define SIGSEGV 11
#define SIG_DFL ((void (*)(int))0)
#define SIG_IGN ((void (*)(int))1)
void (*signal(int sig, void (*f)(int)))(int);
#endif
