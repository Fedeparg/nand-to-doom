/* stdin */
#include <stdio.h>

int main(void)
{
    int a, b, c;
    char line[64], word[32];
    long n = 0, bytes = 0;

    if (scanf("%d %d", &a, &b) != 2)
        return 1;
    printf("sum %d\n", a + b);
    getchar();
    if (!fgets(line, sizeof line, stdin))
        return 2;
    printf("line: %s", line);
    if (scanf("%31s", word) != 1)
        return 3;
    printf("word: %s\n", word);
    c = getchar();
    ungetc(c, stdin);
    while ((c = getchar()) != EOF) {
        bytes++;
        n += c == '\n';
    }
    printf("rest: %ld bytes, %ld lines, eof %d\n", bytes, n, !!feof(stdin));
    return 0;
}
