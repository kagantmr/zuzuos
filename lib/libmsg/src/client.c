/**
 * @file
 * @brief Using services.
 */

#include <msg/client.h>
#include <proto/name.h>
#include <proto/session.h>
#include <string.h>
#include <zuzu/msg.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

/** @brief Delay between lookups while waiting for a service, in milliseconds. */
#define LOOKUP_STEP_MS 10

/**
 * @brief Calls the name service.
 *
 * @param[in] op   NAME_REGISTER or NAME_FIND.
 * @param[in] name Service name.
 * @param[in] give Port to register, or NULL.
 * @param[in] take Receives the port found, or NULL.
 * @return ZUZU_OK, or an error code.
 */
static Err CallNames(uint32_t op, const char *name, const Handle *give, Handle *take)
{
    NameRequest req = {.op = op};
    size_t len = strlen(name);
    if (len >= sizeof(req.name))
        return ERR_OVERFLOW;
    memcpy(req.name, name, len);
    CallSpec call = {
        .req = &req, .req_len = sizeof(req), .give = give, .give_perms = PERM_SEND, .take = take};
    return CallServiceEx(NAME_PORT, &call);
}

Err RegisterService(const char *name, Handle port)
{
    return CallNames(NAME_REGISTER, name, &port, NULL);
}

Err FindService(const char *name, Duration timeout, Handle *port)
{
    *port = HANDLE_NONE;
    uint64_t start = GetUptimeMs();
    for (;;) {
        Err rc = CallNames(NAME_FIND, name, NULL, port);
        if (rc != ERR_NOENT || (timeout != TIMEOUT_INFINITE && GetUptimeMs() - start >= timeout))
            return rc;
        Sleep(LOOKUP_STEP_MS);
    }
}

Err CallServiceEx(Handle port, CallSpec *call)
{
    call->rep_len = 0;
    if (call->take)
        *call->take = HANDLE_NONE;
    if (call->req_len > MSG_BUF_SIZE)
        return ERR_OVERFLOW;

    Handle copy = HANDLE_NONE;
    if (call->give)
        TRY(CopyHandle(*call->give, call->give_perms, &copy));
    WriteMessage(call->req, call->req_len);
    uint32_t got = 0;
    Handle back = HANDLE_NONE;
    Err rc = CallPortTimeout(port, call->req_len, copy,
                             call->timeout ? call->timeout : TIMEOUT_INFINITE, &got, &back);
    CloseHandle(&copy);
    if (rc != ZUZU_OK)
        return rc;

    ProtoReply head = {.status = ERR_MALFORMED};
    if (got >= sizeof(head))
        ReadMessage(&head, sizeof(head));
    if (call->rep) {
        call->rep_len = got < call->rep_size ? got : call->rep_size;
        ReadMessage(call->rep, call->rep_len);
    }
    if (head.status == ZUZU_OK) {
        uint32_t min = call->rep_min ? call->rep_min : call->rep_size;
        if ((call->rep && got < min) || (call->take && back < 0))
            head.status = ERR_MALFORMED;
    }
    if (head.status == ZUZU_OK && call->take)
        *call->take = back;
    else
        CloseHandle(&back);
    return head.status;
}

Err CallService(Handle port, const void *req, uint32_t req_len, void *rep, uint32_t rep_size)
{
    CallSpec call = {.req = req, .req_len = req_len, .rep = rep, .rep_size = rep_size};
    return CallServiceEx(port, &call);
}

/**
 * @brief Opens the session on the service's public port.
 *
 * @param[in,out] conn Session; receives its port.
 * @param[in]     spec How to open it.
 * @param[out]    rep  Receives the service's limits.
 * @return ZUZU_OK, or an error code.
 */
static Err Open(Conn *conn, const ConnSpec *spec, SessionOpenReply *rep)
{
    TRY(CreatePort(&conn->live));
    Handle public;
    TRY(FindService(spec->service, spec->timeout, &public));
    ProtoRequest req = {.op = SESSION_OPEN};
    CallSpec call = {.req = &req,
                     .req_len = sizeof(req),
                     .rep = rep,
                     .rep_size = sizeof(*rep),
                     .give = &conn->live,
                     .give_perms = PERM_WAIT,
                     .take = &conn->port};
    Err rc = CallServiceEx(public, &call);
    CloseHandle(&public);
    return rc;
}

/**
 * @brief Swaps doorbells, if the spec asks for them.
 *
 * @param[in,out] conn Session; receives the service's doorbell.
 * @param[in]     spec How to open it.
 * @return ZUZU_OK, or an error code.
 */
static Err SwapBells(Conn *conn, const ConnSpec *spec)
{
    const Handle *event = spec->event;
    SessionBellRequest req = {.op = SESSION_BELL, .bits = spec->event_bits};
    if (spec->loop) {
        TRY(AddLoopBell(spec->loop, spec->on_bell, spec->ctx, &conn->loop_bit));
        conn->loop = spec->loop;
        event = &spec->loop->event;
        req.bits = 1u << conn->loop_bit;
    }
    if (!event)
        return ZUZU_OK;
    SessionBellReply rep;
    CallSpec call = {.req = &req,
                     .req_len = sizeof(req),
                     .rep = &rep,
                     .rep_size = sizeof(rep),
                     .give = event,
                     .give_perms = PERM_SEND,
                     .take = &conn->bell};
    TRY(CallServiceEx(conn->port, &call));
    conn->bell_bits = rep.bits;
    return ZUZU_OK;
}

/**
 * @brief Creates and shares memory, if the spec or the service asks for it.
 *
 * @param[in,out] conn  Session; receives the memory.
 * @param[in]     spec  How to open it.
 * @param[in]     limit The service's limits.
 * @return ZUZU_OK, or an error code.
 */
static Err ShareShm(Conn *conn, const ConnSpec *spec, const SessionOpenReply *limit)
{
    size_t size = spec->shm_size > limit->shm_min ? spec->shm_size : limit->shm_min;
    if (size == 0)
        return ZUZU_OK;
    if (size > limit->shm_max)
        return ERR_OVERFLOW;
    TRY(CreateSharedMemory(&conn->shm, size));
    ProtoRequest req = {.op = SESSION_SHM};
    CallSpec call = {.req = &req,
                     .req_len = sizeof(req),
                     .give = &conn->shm.mem,
                     .give_perms = PERM_MAP | PERM_WRITE};
    return CallServiceEx(conn->port, &call);
}

/**
 * @brief Finishes opening the session.
 *
 * @param[in] conn Session.
 * @param[in] spec How to open it.
 * @return ZUZU_OK, or an error code.
 */
static Err Start(const Conn *conn, const ConnSpec *spec)
{
    ProtoRequest req = {.op = SESSION_START};
    if (!spec->start)
        return CallService(conn->port, &req, sizeof(req), NULL, 0);
    if (spec->start->req_len < sizeof(req))
        return ERR_BADARG;
    memcpy(&req, spec->start->req, sizeof(req));
    return req.op == SESSION_START ? CallServiceEx(conn->port, spec->start) : ERR_BADARG;
}

/**
 * @brief Tells the service the session is over and frees everything it holds.
 *
 * @param[in,out] conn Session, open or partly open.
 */
static void Release(Conn *conn)
{
    ProtoRequest req = {.op = SESSION_CLOSE};
    if (conn->port >= 0)
        CallService(conn->port, &req, sizeof(req), NULL, 0);
    if (conn->loop)
        RemoveLoopSource(conn->loop, conn->loop_bit);
    FreeSharedMemory(&conn->shm);
    CloseHandle(&conn->port);
    CloseHandle(&conn->bell);
    CloseHandle(&conn->live);
    *conn = (Conn){.port = HANDLE_NONE, .live = HANDLE_NONE, .bell = HANDLE_NONE};
}

Err OpenConnection(Conn *conn, const ConnSpec *spec)
{
    *conn = (Conn){.port = HANDLE_NONE, .live = HANDLE_NONE, .bell = HANDLE_NONE};
    SessionOpenReply limit = {0};
    Err rc = Open(conn, spec, &limit);
    if (rc == ZUZU_OK)
        rc = SwapBells(conn, spec);
    if (rc == ZUZU_OK)
        rc = ShareShm(conn, spec, &limit);
    if (rc == ZUZU_OK)
        rc = Start(conn, spec);
    if (rc != ZUZU_OK) {
        Release(conn);
        return rc;
    }
    conn->open = true;
    return ZUZU_OK;
}

Err NotifyConnection(const Conn *conn)
{
    if (!conn->open || conn->bell < 0)
        return ERR_NOTCONN;
    return Signal(conn->bell, conn->bell_bits, false);
}

void CloseConnection(Conn *conn)
{
    if (conn->open)
        Release(conn);
}
