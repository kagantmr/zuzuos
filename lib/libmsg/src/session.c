/**
 * @file
 * @brief Service side of sessions.
 */

#include "internal.h"
#include <proto/session.h>
#include <stdlib.h>
#include <zuzu/zuzu.h>

/** @brief Session size rounded up so that the service's state after it is aligned. */
#define STATE_OFFSET ((sizeof(Session) + 15u) & ~(size_t)15u)

/**
 * @brief Loop callback: free every ended session.
 *
 * @param[in] ctx The server.
 */
static void Reap(void *ctx)
{
    Server *server = ctx;
    Session **at = &server->sessions;
    while (*at) {
        Session *s = *at;
        if (!s->ended) {
            at = &s->next;
            continue;
        }
        *at = s->next;
        server->open--;
        if (s->started && server->spec.sessions->on_close)
            server->spec.sessions->on_close(s);
        FreeSharedMemory(&s->shm);
        CloseHandle(&s->live);
        CloseHandle(&s->bell);
        free(s);
    }
}

/**
 * @brief Loop callback: a client may have rung.
 *
 * @param[in] ctx The server.
 */
static void OnBell(void *ctx)
{
    Server *server = ctx;
    if (!server->spec.sessions->on_bell)
        return;
    for (Session *s = server->sessions; s; s = s->next)
        if (s->started && !s->ended)
            server->spec.sessions->on_bell(s);
}

/**
 * @brief Loop callback: a client may have died.
 *
 * @param[in] ctx The server.
 */
static void OnDeath(void *ctx)
{
    Server *server = ctx;
    for (Session *s = server->sessions; s; s = s->next)
        if (!IsHandleAlive(s->live))
            EndSession(s);
}

Err SessionsInit(Server *server)
{
    TRY(AddLoopBell(server->loop, OnBell, server, &server->bell_bit));
    return ReserveLoopBit(server->loop, OnDeath, server, &server->death_bit);
}

Session *SessionFind(Server *server, Marker id)
{
    for (Session *s = server->sessions; s; s = s->next)
        if (s->id == id && !s->ended)
            return s;
    return NULL;
}

void EndSession(Session *s)
{
    if (s->ended)
        return;
    s->ended = true;
    SetLoopTimer(s->server->loop, &s->server->reaper, 0, Reap, s->server);
}

Err NotifySession(Session *s)
{
    return s->bell >= 0 ? Signal(s->bell, s->bell_bits, false) : ZUZU_OK;
}

/**
 * @brief Picks a marker no open session has.
 *
 * @param[in] server Server.
 * @return The marker.
 */
static Marker NextId(Server *server)
{
    for (;;) {
        Marker id = server->next_id++;
        bool taken = id == MARKER_NONE;
        for (const Session *s = server->sessions; s && !taken; s = s->next)
            taken = s->id == id;
        if (!taken)
            return id;
    }
}

/**
 * @brief Handles SESSION_OPEN.
 *
 * @param[in] r The call.
 * @return As an OpFn.
 */
static Err Open(Request *r)
{
    Server *server = r->server;
    const SessionClass *class = server->spec.sessions;
    if (r->grant < 0)
        return ERR_BADARG;
    Reap(server);
    if (server->open >= class->max)
        return ERR_BUSY;

    Session *s = calloc(1, STATE_OFFSET + class->state_size);
    if (!s)
        return ERR_NOMEM;
    s->server = server;
    s->state = (uint8_t *)s + STATE_OFFSET;
    s->id = NextId(server);
    s->bell = HANDLE_NONE;
    TakeRequestHandle(r, &s->live);

    Handle own = HANDLE_NONE;
    Err rc = Bind(EVENT_PORT, server->loop->event, s->live, server->death_bit);
    if (rc == ZUZU_OK)
        rc = DuplicateHandle(server->port, (HandlePerms)(PERM_SEND | PERM_TXFR), s->id, &own);
    if (rc != ZUZU_OK) {
        CloseHandle(&s->live);
        free(s);
        return rc;
    }
    s->next = server->sessions;
    server->sessions = s;
    server->open++;

    SessionOpenReply rep = {.shm_min = (uint32_t)class->shm_min,
                            .shm_max = (uint32_t)class->shm_max};
    rc = ReplyMove(r, &rep, sizeof(rep), &own);
    if (rc != ZUZU_OK)
        EndSession(s);
    return rc;
}

/**
 * @brief Handles SESSION_BELL.
 *
 * @param[in] r   The call.
 * @param[in] s   The caller's session.
 * @param[in] req The request.
 * @return As an OpFn.
 */
static Err SwapBells(Request *r, Session *s, const SessionBellRequest *req)
{
    if (r->len < sizeof(*req) || r->grant < 0 || req->bits == 0 || (req->bits & EVENT_WAIT_ALL))
        return ERR_BADARG;
    CloseHandle(&s->bell);
    TakeRequestHandle(r, &s->bell);
    s->bell_bits = req->bits;
    SessionBellReply rep = {.bits = 1u << s->server->bell_bit};
    return ReplyWithHandle(r, &rep, sizeof(rep), s->server->loop->event, PERM_SEND);
}

/**
 * @brief Handles SESSION_SHM.
 *
 * @param[in] r The call.
 * @param[in] s The caller's session.
 * @return As an OpFn.
 */
static Err TakeShm(Request *r, Session *s)
{
    const SessionClass *class = s->server->spec.sessions;
    if (s->started || s->shm.ptr)
        return ERR_DUPLICATE;
    if (r->grant < 0)
        return ERR_BADARG;
    size_t size = 0;
    TRY(QueryHandleSize(r->grant, &size));
    if (size < class->shm_min || size > class->shm_max)
        return ERR_BADARG;
    TRY(MapSharedMemory(&s->shm, r->grant, PROT_READ | PROT_WRITE));
    r->grant = HANDLE_NONE;
    return ZUZU_OK;
}

/**
 * @brief Handles SESSION_START.
 *
 * @param[in] r   The call.
 * @param[in] s   The caller's session.
 * @param[in] msg The request.
 * @return As an OpFn.
 */
static Err Start(Request *r, Session *s, const void *msg)
{
    const SessionClass *class = s->server->spec.sessions;
    if (s->started)
        return ERR_DUPLICATE;
    if (r->len < class->start_min_len || (class->shm_min > 0 && !s->shm.ptr))
        return ERR_BADARG;
    r->session = s;
    Err rc = class->on_start ? class->on_start(r, msg) : ZUZU_OK;
    if (rc == ZUZU_OK)
        s->started = true;
    else
        EndSession(s);
    return rc;
}

Err SessionServe(Request *r, Session *s, const void *msg)
{
    if (r->op == SESSION_OPEN)
        return s ? ERR_DUPLICATE : Open(r);
    if (!s)
        return ERR_NOTCONN;
    switch (r->op) {
    case SESSION_BELL:
        return SwapBells(r, s, msg);
    case SESSION_SHM:
        return TakeShm(r, s);
    case SESSION_START:
        return Start(r, s, msg);
    case SESSION_CLOSE:
        EndSession(s);
        return ZUZU_OK;
    default:
        return ERR_NOSYS;
    }
}
