/**
 * @file
 * @brief date: print the date and time in the system time zone, or in UTC with -u.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <time/time.h>

int main(int argc, char **argv)
{
    int i = 1;
    if (i < argc && strcmp(argv[i], "-u") == 0) {
        setenv("TZ", "UTC0", 1);
        i++;
    }
    const char *format = "%a %b %e %H:%M:%S %Z %Y";
    if (i < argc && argv[i][0] == '+')
        format = argv[i++] + 1;
    if (i < argc) {
        printf("usage: date [-u] [+<strftime format>]\n");
        return 2;
    }

    int64_t us;
    if (!ReadTime(&us)) {
        printf("date: the clock is not set yet\n");
        return 1;
    }
    time_t now = (time_t)(us / 1000000);
    char text[256];
    size_t n = strftime(text, sizeof(text), format, localtime(&now));
    if (n == 0 && format[0]) {
        printf("date: the result is too long\n");
        return 1;
    }
    text[n] = '\0';
    printf("%s\n", text);
    return 0;
}
