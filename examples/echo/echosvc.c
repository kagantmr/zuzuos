/**
 * @file
 * @brief Echo service: the smallest libmsg service with sessions.
 */

#include "echo.h"
#include <ctype.h>
#include <msg/session.h>
#include <util/log.h>

/** @brief State of one client. */
typedef struct {
    uint32_t total; /**< Bytes echoed. */
} Echo;

/** @brief Upper-case the shared bytes in place. */
static Err Send(Request *r, const void *msg)
{
    const EchoRequest *req = msg;
    Echo *e = r->session->state;
    uint8_t *buf = r->session->shm.ptr;

    if (req->len > r->session->shm.size)
        return ERR_OVERFLOW;
    for (uint32_t i = 0; i < req->len; i++)
        buf[i] = (uint8_t)toupper(buf[i]);
    e->total += req->len;

    EchoReply rep = {.total = e->total};
    return ReplyMessage(r, &rep, sizeof(rep));
}

/** @brief Say goodbye to a client that left or died. */
static void OnClose(Session *s)
{
    const Echo *e = s->state;
    LOG_INFO("echosvc", "client gone after %u bytes", (unsigned)e->total);
}

static const Op kOps[] = {
    {ECHO_SEND, sizeof(EchoRequest), OP_SESSION, Send},
};

static const SessionClass kSessions = {
    .state_size = sizeof(Echo),
    .max = 16,
    .shm_min = 4096,
    .shm_max = 65536,
    .on_close = OnClose,
};

int main(void)
{
    Loop loop;
    Server server;
    TRY(InitLoop(&loop));
    TRY(StartServer(&server, &loop,
                    &(ServerSpec){.name = ECHO_SERVICE,
                                  .ops = kOps,
                                  .op_count = OP_COUNT(kOps),
                                  .sessions = &kSessions}));
    return RunLoop(&loop);
}
