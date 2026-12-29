#include "api/session.h"
#include "api/socket.h"

/** @brief SESSION_START: an empty socket list. */
static Err OnStart(Request *r, const void *msg)
{
    (void)msg;
    ListInit(&SocketsOf(r->session)->sockets);
    return ZUZU_OK;
}

const SessionClass session_class = {
    .state_size = sizeof(SessionSockets),
    .max = SESSION_MAX,
    .on_start = OnStart,
    .on_close = SocketCloseAll,
};

/** @brief Answers with the number of the socket that took over the call's memory. */
static Err ReplySock(Request *r, const Socket *s)
{
    r->grant = HANDLE_NONE;
    SockOpenReply rep = {.status = ZUZU_OK, .sock = s->id};
    return ReplyMessage(r, &rep, sizeof(rep));
}

Err OpSockOpen(Request *r, const void *msg)
{
    const SockOpenRequest *req = msg;
    Socket *s;
    TRY(SocketOpen(r->session, req->kind, r->grant, &s));
    return ReplySock(r, s);
}

Err OpSockAccept(Request *r, const void *msg)
{
    const SockRequest *req = msg;
    Socket *listener = SocketFor(req->sock, r->session);
    if (!listener)
        return ERR_NOENT;
    Socket *s;
    TRY(SocketAccept(listener, r->grant, &s));
    return ReplySock(r, s);
}

Err OpSockBind(Request *r, const void *msg)
{
    const SockBindRequest *req = msg;
    Socket *s = SocketFor(req->sock, r->session);
    return s ? SocketBind(s, req->port) : ERR_NOENT;
}

Err OpSockListen(Request *r, const void *msg)
{
    const SockListenRequest *req = msg;
    Socket *s = SocketFor(req->sock, r->session);
    return s ? SocketListen(s, req->port, (int)req->backlog) : ERR_NOENT;
}

Err OpSockConnect(Request *r, const void *msg)
{
    const SockConnectRequest *req = msg;
    Socket *s = SocketFor(req->sock, r->session);
    return s ? SocketConnect(s, req->ip, req->port) : ERR_NOENT;
}

Err OpSockSetOpt(Request *r, const void *msg)
{
    const SockOptRequest *req = msg;
    Socket *s = SocketFor(req->sock, r->session);
    return s ? SocketSetOpt(s, req->opt, req->value) : ERR_NOENT;
}

Err OpSockClose(Request *r, const void *msg)
{
    const SockRequest *req = msg;
    Socket *s = SocketFor(req->sock, r->session);
    if (!s)
        return ERR_NOENT;
    SocketClose(s);
    return ZUZU_OK;
}
