/**
 * @file
 * @brief mkdir: create directories.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

int main(int argc, char *argv[])
{
    if (argc < 2) {
        fputs("usage: mkdir directory...\n", stderr);
        return 2;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        if (mkdir(argv[i], 0777) != 0) {
            fprintf(stderr, "mkdir: cannot create '%s': %s\n", argv[i], strerror(errno));
            status = 1;
        }
    }
    return status;
}
