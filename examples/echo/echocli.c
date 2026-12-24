/**
 * @file
 * @brief Echo client: sends its argument to echosvc and prints what comes back.
 */

#include "echo.h"
#include <msg/client.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    const char *text = argc > 1 ? argv[1] : "hello";
    uint32_t len = (uint32_t)strlen(text) + 1;

    Conn c;
    TRY(OpenConnection(&c,
                       &(ConnSpec){.service = ECHO_SERVICE, .timeout = 1000, .shm_size = 4096}));
    if (len > c.shm.size)
        return ERR_OVERFLOW;
    memcpy(c.shm.ptr, text, len);

    EchoRequest req = {.op = ECHO_SEND, .len = len};
    EchoReply rep;
    TRY(CallService(c.port, &req, sizeof(req), &rep, sizeof(rep)));
    printf("%s (%u bytes)\n", (const char *)c.shm.ptr, (unsigned)rep.total);

    CloseConnection(&c);
    return ZUZU_OK;
}
