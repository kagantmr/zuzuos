/**
 * @file
 * @brief crash: kill a driver to test its restart. Needs a build with CONFIG_CRASH_TOOL.
 */

#include <msg/client.h>
#include <proto/mon.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char *argv[])
{
    MonCrashRequest req = {.op = MON_CRASH};
    if (argc < 2 || argc > 3 || strlen(argv[1]) >= sizeof(req.name)) {
        fputs("usage: crash driver [delay-ms]\n", stderr);
        return 2;
    }
    strcpy(req.name, argv[1]);
    if (argc == 3) {
        char *end;
        req.delay_ms = (uint32_t)strtoul(argv[2], &end, 10);
        if (end == argv[2] || *end) {
            fprintf(stderr, "crash: bad delay '%s'\n", argv[2]);
            return 2;
        }
    }

    Handle port;
    if (FindService(MON_SERVICE, TIMEOUT_POLL, &port) != ZUZU_OK) {
        fputs("crash: this build has no crash tool\n", stderr);
        return 1;
    }
    Err rc = CallService(port, &req, sizeof(req), NULL, 0);
    if (rc == ERR_NOENT)
        fprintf(stderr, "crash: %s is not running\n", req.name);
    else if (rc == ERR_NOPERM)
        fprintf(stderr, "crash: %s has no restart flag\n", req.name);
    else if (rc != ZUZU_OK)
        fprintf(stderr, "crash: %s\n", StrToError(rc));
    return rc == ZUZU_OK ? 0 : 1;
}
