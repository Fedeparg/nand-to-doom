#include <stdio.h>

int main(int argc, char **argv)
{
    printf("Hello from %s, compiled inside the machine (%d arguments)\n", argv[0], argc - 1);
    return 0;
}
