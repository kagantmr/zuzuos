/**
 * @file
 * @brief Serving calls.
 */

#include "internal.h"
#include <msg/client.h>
#include <string.h>
#include <zuzu/msg.h>
#include <zuzu/zuzu.h>

/** @brief Most calls handled before the loop looks at its other sources. */
#define CALLS_PER_PASS 32

Err TakeRequestHandle(Request *r, Handle *out)
{
    *out = r->grant;
    r->grant = HANDLE_NONE;
    return *out >= 0 ? ZUZU_OK : ERR_BADARG;
}

Err ReplyMove(Request *r, const void *rep, uint32_t len, Handle *move)
{
    Err rc = r->answered ? ERR_BADARG : len > MSG_BUF_SIZE ? ERR_OVERFLOW : ZUZU_OK;
    if (rc == ZUZU_OK) {
        WriteMessage(rep, len);
        r->answered = true;
        rc = Reply(len, move ? *move : HANDLE_NONE);
    }
    if (move)
        CloseHandle(move);
    return rc;
}

Err ReplyMessage(Request *r, const void *rep, uint32_t len) { return ReplyMove(r, rep, len, NULL); }

Err ReplyWithHandle(Request *r, const void *rep, uint32_t len, Handle h, uint32_t perms)
{
    static const ProtoReply kOk = {.status = ZUZU_OK};
    Handle copy;
    TRY(CopyHandle(h, perms, &copy));
    if (!rep) {
        rep = &kOk;
        len = sizeof(kOk);
    }
    return ReplyMove(r, rep, len, &copy);
}

Err DeferRequest(Request *r, Deferred *out)
{
    *out = (Deferred){0};
    if (r->answered)
        return ERR_BADARG;
    TRY(Hold(&out->ticket));
    out->waiting = true;
    r->answered = true;
    return ZUZU_OK;
}

Err ReplyDeferred(Deferred *d, const void *rep, uint32_t len)
{
    if (!d->waiting)
        return ERR_BADARG;
    if (len > MSG_BUF_SIZE)
        return ERR_OVERFLOW;
    WriteMessage(rep, len);
    d->waiting = false;
    Err rc = ReplyTo(d->ticket, len, HANDLE_NONE);
    return rc == ERR_NOENT ? ERR_DEAD : rc;
}

/**
 * @brief Finds and runs the handler for a call.
 *
 * @param[in] r   The call.
 * @param[in] msg The request.
 * @return The handler's result, or why there was none to run.
 */
static Err Dispatch(Request *r, const void *msg)
{
    const ServerSpec *spec = &r->server->spec;
    if (r->len < sizeof(ProtoRequest))
        return ERR_BADARG;

    if (spec->sessions) {
        Session *s = NULL;
        if (r->sender != MARKER_NONE) {
            s = SessionFind(r->server, r->sender);
            if (!s)
                return ERR_NOTCONN;
        }
        if (PROTO_OF(r->op) == PROTO_SESSION)
            return SessionServe(r, s, msg);
        if (s && !s->started)
            return ERR_NOTCONN;
        r->session = s;
    }

    for (uint32_t i = 0; i < spec->op_count; i++) {
        const Op *op = &spec->ops[i];
        if (op->op != r->op)
            continue;
        if ((op->flags & OP_SESSION) && !r->session)
            return ERR_NOTCONN;
        if (r->len < op->min_len || ((op->flags & OP_HANDLE) && r->grant < 0))
            return ERR_BADARG;
        return op->fn(r, msg);
    }
    return ERR_NOSYS;
}

/**
 * @brief Handles one received call, and makes sure it is answered and its handle closed.
 *
 * @param[in] server Server.
 * @param[in] in     What was received.
 */
static void Serve(Server *server, const PortWaitResult *in)
{
    uint64_t msg[MSG_BUF_SIZE / sizeof(uint64_t)] = {0};
    ReadMessage(msg, in->xlen);
    ProtoRequest head;
    memcpy(&head, msg, sizeof(head));

    Request r = {.server = server,
                 .sender = in->sender,
                 .op = head.op,
                 .len = (uint32_t)in->xlen,
                 .grant = in->granted};
    ProtoReply rep = {.status = Dispatch(&r, msg)};
    if (!r.answered)
        ReplyMessage(&r, &rep, sizeof(rep));
    CloseHandle(&r.grant);
}

/**
 * @brief Loop callback: calls are waiting.
 *
 * @param[in] ctx The server.
 */
static void OnCalls(void *ctx)
{
    Server *server = ctx;
    for (int i = 0; i < CALLS_PER_PASS; i++) {
        PortWaitResult in = WaitOnPort(server->port, TIMEOUT_POLL);
        if (in.status != ZUZU_OK)
            return;
        Serve(server, &in);
    }
}

Err StartServer(Server *server, Loop *loop, const ServerSpec *spec)
{
    *server = (Server){.loop = loop,
                       .port = spec->port ? *spec->port : HANDLE_NONE,
                       .spec = *spec,
                       .next_id = 1,
                       .bell_bit = LOOP_MAX_SOURCES,
                       .death_bit = LOOP_MAX_SOURCES};
    if (!spec->port)
        TRY(CreatePort(&server->port));

    uint32_t bit = LOOP_MAX_SOURCES;
    Err rc = AddLoopSource(loop, EVENT_PORT, server->port, OnCalls, server, &bit);
    if (rc == ZUZU_OK && spec->sessions)
        rc = SessionsInit(server);
    if (rc == ZUZU_OK && spec->name)
        rc = RegisterService(spec->name, server->port);
    if (rc != ZUZU_OK) {
        RemoveLoopSource(loop, bit);
        if (spec->sessions) {
            RemoveLoopSource(loop, server->bell_bit);
            RemoveLoopSource(loop, server->death_bit);
        }
        CloseHandle(&server->port);
    }
    return rc;
}
