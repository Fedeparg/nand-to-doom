#ifndef N2D_STDIO_IMPL_H
#define N2D_STDIO_IMPL_H
#include <stdio.h>

#define F_CANREAD 1
#define F_CANWRITE 2
#define F_APPEND 4
#define F_EOF 8
#define F_ERR 16
#define F_OWNBUF 32     /* buf came from malloc */
#define F_HEAP 64       /* the FILE came from malloc */
#define F_WRITING 128   /* buf holds pending output */
#define F_OPEN 256

#define MODE_AUTO (-1)  /* line buffered on a terminal, else fully */
#define UNGET_MAX 8

struct __file {
    int fd;
    int flags;
    int mode;               /* _IOFBF, _IOLBF, _IONBF or MODE_AUTO */
    unsigned char *buf;
    size_t cap;
    size_t rpos, rend;      /* unread input is buf[rpos..rend) */
    size_t wlen;            /* pending output is buf[0..wlen) */
    int nunget;
    unsigned char unget[UNGET_MAX];
    unsigned char one;      /* buffer of an unbuffered stream */
    struct __file *next;    /* streams opened with fopen */
};

extern struct __file *__open_files;

void __stdio_use(void);                 /* arranges the flush at exit */
int __fflush_write(FILE *f);
int __prepare_read(FILE *f);
int __prepare_write(FILE *f);
size_t __fwrite_bytes(const void *p, size_t n, FILE *f);
int __parse_mode(const char *mode, int *oflags);
void __file_init(FILE *f, int fd, int flags, int mode, unsigned char *buf, size_t cap);
#endif
