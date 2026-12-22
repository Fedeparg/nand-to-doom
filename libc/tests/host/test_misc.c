/* environment, addresses, getopt, small integer functions */
#include <arpa/inet.h>
#include <unistd.h>
#include "t.h"

char *n2d_getenv(const char *);
int n2d_setenv(const char *, const char *, int);
int n2d_unsetenv(const char *);
int n2d_putenv(char *);
extern char **n2d_environ;
int n2d_inet_pton(int, const char *, void *);
char *n2d_inet_ntoa(struct in_addr);
uint16_t n2d_htons(uint16_t);
uint32_t n2d_htonl(uint32_t);
int n2d_getopt(int, char *const[], const char *);
extern int n2d_optind, n2d_opterr, n2d_optopt;
extern char *n2d_optarg;
int n2d_rand(void);
void n2d_srand(unsigned);

int main(int argc, char **argv)
{
    long it;
    T_INIT();

    CHECK(n2d_getenv("A") == NULL, "empty env");
    CHECK(n2d_setenv("A", "1", 0) == 0 && !strcmp(n2d_getenv("A"), "1"), "setenv");
    CHECK(n2d_setenv("A", "2", 0) == 0 && !strcmp(n2d_getenv("A"), "1"), "no overwrite");
    CHECK(n2d_setenv("A", "2", 1) == 0 && !strcmp(n2d_getenv("A"), "2"), "overwrite");
    CHECK(n2d_setenv("AB", "3", 1) == 0 && !strcmp(n2d_getenv("AB"), "3"), "second");
    CHECK(n2d_setenv("B=C", "3", 1) == -1 && n2d_errno == EINVAL, "bad name");
    {
        static char e[] = "C=x=y";
        CHECK(n2d_putenv(e) == 0 && !strcmp(n2d_getenv("C"), "x=y"), "putenv");
    }
    CHECK(n2d_unsetenv("A") == 0 && !n2d_getenv("A") && !strcmp(n2d_getenv("AB"), "3")
          && !strcmp(n2d_getenv("C"), "x=y"), "unsetenv");
    CHECK(n2d_environ && n2d_environ[0] && n2d_environ[1] && !n2d_environ[2], "environ shape");

    for (it = 0; it < 5000 * t_scale; it++) {
        static const char al[] = "0123456789..";
        char s[24];
        unsigned char a[4] = { 0 }, b[4] = { 0 };
        int n = (int)rn(18), i, r1, r2;
        uint32_t u = (uint32_t)rnd();
        if (rn(2)) {
            snprintf(s, sizeof s, "%u.%u.%u.%u", rn(300), rn(300), rn(20), rn(300));
        } else {
            for (i = 0; i < n; i++)
                s[i] = al[rn(12)];
            s[n] = 0;
        }
        r1 = n2d_inet_pton(AF_INET, s, a);
        r2 = inet_pton(AF_INET, s, b);
        CHECK(r1 == r2 && (r1 != 1 || !memcmp(a, b, 4)), "inet_pton %s %d/%d", s, r1, r2);
        {
            struct in_addr in;
            char mine[20];
            in.s_addr = u;
            strcpy(mine, n2d_inet_ntoa(in));
            CHECK(!strcmp(mine, inet_ntoa(in)), "inet_ntoa");
        }
        CHECK(n2d_htonl(u) == htonl(u) && n2d_htons((uint16_t)u) == htons((uint16_t)u), "htonl");
    }

    for (it = 0; it < 4000 * t_scale; it++) {
        static char *words[] = { "-a", "-b", "-c", "val", "-ab", "-bfoo", "--", "-", "-x", "-cab", "-:" };
        static const char *specs[] = { "ab:c", ":ab:c", "abc" };
        const char *spec = specs[rn(3)];
        char *args[10];
        int n = 1 + (int)rn(6), i, r1, r2, guard = 0;
        args[0] = "prog";
        for (i = 1; i < n; i++)
            args[i] = words[rn(11)];
        args[n] = NULL;
        n2d_optind = 0; n2d_opterr = 0;
        optind = 0; opterr = 0;
        do {
            char posix[16];
            /* '+' stops glibc from permuting the arguments */
            snprintf(posix, sizeof posix, "+%s", spec);
            r1 = n2d_getopt(n, args, spec);
            r2 = getopt(n, args, posix);
            CHECK(r1 == r2, "getopt %d/%d", r1, r2);
            if (r1 == '?' || r1 == ':')
                CHECK(n2d_optopt == optopt, "optopt");
            else if (r1 != -1 && strchr(spec, r1) && strchr(spec, r1)[1] == ':')
                CHECK(n2d_optarg && optarg && !strcmp(n2d_optarg, optarg), "optarg");
        } while (r1 != -1 && r1 == r2 && ++guard < 20);
        CHECK(n2d_optind == optind, "optind %d/%d", n2d_optind, optind);
    }

    n2d_srand(7);
    {
        int a = n2d_rand(), b = n2d_rand();
        n2d_srand(7);
        CHECK(n2d_rand() == a && n2d_rand() == b && a != b && a >= 0 && b >= 0, "rand");
    }
    return t_done("misc");
}
