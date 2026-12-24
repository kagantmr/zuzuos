/**
 * @file hello.c
 * @brief Out-of-tree example: normalizes its first argument as a path.
 */
#include <stdio.h>
#include <util/path.h>

int main(int argc, char **argv)
{
    char out[128];
    const char *in = argc > 1 ? argv[1] : "/bin/../system/./services.manifest";

    if (!NormalizePath(in, out, sizeof(out))) {
        printf("hello: %s does not fit\n", in);
        return 1;
    }
    printf("hello: %s -> %s\n", in, out);
    return 0;
}
