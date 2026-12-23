/* stdio on named files, without seeking (lseek is not Linux-compatible).
 * argv[3] is a writable directory. */
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include "check.h"

int main(int argc, char **argv)
{
    char path[512], line[64], word[16];
    static char block[20000], back[20000];
    FILE *f;
    int i, n = 0, fd;

    CHECK(argc == 4);
    snprintf(path, sizeof path, "%s/files.tmp", argv[3]);
    f = fopen(path, "w");
    CHECK(f != NULL);
    for (i = 0; i < 2000; i++)
        CHECK(fprintf(f, "line %d\n", i) > 0);
    CHECK(fclose(f) == 0);
    f = fopen(path, "a");
    CHECK(f && fputs("tail word 77\n", f) >= 0 && fclose(f) == 0);
    f = fopen(path, "r");
    CHECK(f != NULL);
    for (i = 0; i < 2000; i++) {
        int v = -1;
        CHECK(fgets(line, sizeof line, f) && sscanf(line, "line %d", &v) == 1 && v == i);
    }
    CHECK(fscanf(f, "tail %15s %d", word, &n) == 2 && !strcmp(word, "word") && n == 77);
    CHECK(fgetc(f) == '\n' && fgetc(f) == EOF && feof(f) && !ferror(f));
    CHECK(fclose(f) == 0);

    for (i = 0; i < (int)sizeof block; i++)
        block[i] = (char)(i * 7);
    f = fopen(path, "wb");
    CHECK(f && fwrite(block, 3, 5000, f) == 5000 && fwrite(block + 15000, 1, 5000, f) == 5000);
    CHECK(fclose(f) == 0);
    f = fopen(path, "rb");
    CHECK(f && fread(back, 1, 100, f) == 100 && fread(back + 100, 1, sizeof back, f) == sizeof back - 100);
    CHECK(!memcmp(block, back, sizeof block) && feof(f));
    fclose(f);

    fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    CHECK(fd == -1 && errno == EEXIST);
    CHECK(fopen("/nonexistent/x", "r") == NULL && errno == ENOENT);
    CHECK(!strcmp(strerror(errno), "No such file or directory"));
    errno = 0;
    CHECK(write(77, "x", 1) == -1 && errno == EBADF);
    /* left open on purpose: exit must flush it */
    f = fopen(path, "w");
    fputs("flushed at exit\n", f);
    printf("%s\n", failures ? "files bad" : "files ok");
    return failures != 0;
}
