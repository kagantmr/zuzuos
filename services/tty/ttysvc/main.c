/**
 * @file
 * @brief The terminal service: joins drivers and programs through named endpoints.
 */

#include "ttysvc.h"
#include <string.h>
#include <util/udbg.h>

/** @brief Most sessions at once. */
#define MAX_SESSIONS 64u
/** @brief Most terminals at once. */
#define MAX_ENDPOINTS 16
/** @brief Largest terminal size accepted, in columns or rows. */
#define MAX_CELLS 0xFFFFu

static Endpoint g_endpoints[MAX_ENDPOINTS];
static Server g_server;
static uint32_t g_order;
static uint32_t g_auto_count;

/* ---- endpoints ---- */

Tty *NextConsumer(const Endpoint *ep, const Tty *prev)
{
    for (Session *s = prev ? prev->session->next : g_server.sessions; s; s = s->next) {
        Tty *t = s->state;
        if (s->started && !t->provider && t->endpoint == ep)
            return t;
    }
    return NULL;
}

/** @brief Finds an endpoint by name, or NULL. */
static Endpoint *FindEndpoint(const char *name)
{
    for (int i = 0; i < MAX_ENDPOINTS; i++)
        if (g_endpoints[i].in_use && strcmp(g_endpoints[i].name, name) == 0)
            return &g_endpoints[i];
    return NULL;
}

/** @brief Makes an endpoint, or returns NULL if there are too many. */
static Endpoint *NewEndpoint(const char *name)
{
    for (int i = 0; i < MAX_ENDPOINTS; i++) {
        if (g_endpoints[i].in_use)
            continue;
        g_endpoints[i] = (Endpoint){.in_use = true};
        memcpy(g_endpoints[i].name, name, TTY_NAME_MAX);
        return &g_endpoints[i];
    }
    return NULL;
}

/** @brief Whether an endpoint has a provider. */
static bool HasProvider(const Endpoint *ep)
{
    for (int i = 0; i < MAX_PROVIDERS; i++)
        if (ep->providers[i])
            return true;
    return false;
}

/** @brief Frees an endpoint that nobody is on any more. */
static void DropEndpoint(Endpoint *ep)
{
    if (!HasProvider(ep) && !NextConsumer(ep, NULL))
        ep->in_use = false;
}

/** @brief Picks the first free name of the form ttyN. */
static void AutoName(char out[TTY_NAME_MAX])
{
    do {
        memset(out, 0, TTY_NAME_MAX);
        memcpy(out, "tty", 3);
        out[3] = (char)('0' + (g_auto_count++ % 10));
    } while (FindEndpoint(out));
}

/** @brief The first endpoint without a foreground consumer, else the first one, else NULL. */
static Endpoint *DefaultEndpoint(void)
{
    Endpoint *first = NULL;
    for (int i = 0; i < MAX_ENDPOINTS; i++) {
        Endpoint *ep = &g_endpoints[i];
        if (!ep->in_use || ep->explicit_only || !HasProvider(ep))
            continue;
        if (!ep->fg)
            return ep;
        if (!first)
            first = ep;
    }
    return first;
}

/* ---- sessions ---- */

/** @brief Puts a provider on its endpoint, which is made if it does not exist. */
static Err StartProvider(Tty *t, const TtyStartRequest *req, char name[TTY_NAME_MAX])
{
    if (req->flags & ~(TTY_DIR_BOTH | TTY_EP_EXPLICIT))
        return ERR_BADARG;
    if (name[0] == '\0')
        AutoName(name);
    Endpoint *ep = FindEndpoint(name);
    if (!ep)
        ep = NewEndpoint(name);
    int at = 0;
    while (ep && at < MAX_PROVIDERS && ep->providers[at])
        at++;
    if (!ep || at == MAX_PROVIDERS)
        return ERR_BUSY;
    ep->providers[at] = t;
    ep->explicit_only |= (req->flags & TTY_EP_EXPLICIT) != 0;
    t->provider = true;
    t->dir = (req->flags & TTY_DIR_BOTH) ? (req->flags & TTY_DIR_BOTH) : TTY_DIR_BOTH;
    t->endpoint = ep;
    return ZUZU_OK;
}

static Err OnStart(Request *r, const void *msg)
{
    const TtyStartRequest *req = msg;
    Tty *t = r->session->state;
    TtyStartReply rep = {0};
    memcpy(rep.name, req->name, TTY_NAME_MAX - 1);

    if (req->kind == TTY_KIND_PROVIDER) {
        TRY(StartProvider(t, req, rep.name));
    } else if (req->kind == TTY_KIND_CONSUMER) {
        t->endpoint = rep.name[0] ? FindEndpoint(rep.name) : DefaultEndpoint();
        if (!t->endpoint)
            return ERR_NOENT;
        memcpy(rep.name, t->endpoint->name, TTY_NAME_MAX);
    } else {
        return ERR_BADARG;
    }
    t->session = r->session;
    t->shm = r->session->shm.ptr;
    t->order = g_order++;
    memset(t->shm, 0, sizeof(*t->shm));
    InitShmRing(&t->shm->up_hdr, TTY_RING_DATA_SIZE);
    InitShmRing(&t->shm->down_hdr, TTY_RING_DATA_SIZE);
    InitShmRing(&t->shm->err_hdr, TTY_ERR_DATA_SIZE);
    if (t->provider)
        UserspaceDebugLog("ttysvc: %s has a provider, dir=%u", t->endpoint->name, (unsigned)t->dir);
    (void)ReplyMessage(r, &rep, sizeof(rep));
    return ZUZU_OK;
}

/** @brief Gives the foreground to the oldest consumer that has asked for it before. */
static void PromoteForeground(Endpoint *ep)
{
    Tty *best = NULL;
    for (Tty *t = NULL; (t = NextConsumer(ep, t)) != NULL;)
        if (t->wants_input && !t->session->ended && (!best || t->order < best->order))
            best = t;
    ep->fg = best;
    if (best) {
        best->line_len = 0;
        best->dirty = true;
    }
}

static void OnGone(Session *s)
{
    Tty *t = s->state;
    Endpoint *ep = t->endpoint;
    if (t->provider) {
        for (int i = 0; i < MAX_PROVIDERS; i++)
            if (ep->providers[i] == t)
                ep->providers[i] = NULL;
    } else {
        if (HasOutput(ep))
            RouteOutbound(t, ep); /* its last words */
        if (ep->fg == t)
            PromoteForeground(ep);
    }
    DropEndpoint(ep);
}

/* ---- ops ---- */

static Err OnSetMode(Request *r, const void *msg)
{
    const TtyModeRequest *req = msg;
    Tty *t = r->session->state;
    if (t->provider || (req->mode & ~TTY_MODE_ALL))
        return ERR_BADARG;
    t->mode = req->mode;
    t->line_len = 0;
    return ZUZU_OK;
}

static Err OnGetMode(Request *r, const void *msg)
{
    (void)msg;
    const Tty *t = r->session->state;
    if (t->provider)
        return ERR_BADARG;
    TtyModeReply rep = {.mode = t->mode};
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnFocus(Request *r, const void *msg)
{
    (void)msg;
    Tty *t = r->session->state;
    if (t->provider)
        return ERR_BADARG;
    t->wants_input = true;
    if (t->endpoint->fg != t) {
        t->endpoint->fg = t;
        t->line_len = 0;
        t->dirty = true;
    }
    return ZUZU_OK;
}

static Err OnSetWinsz(Request *r, const void *msg)
{
    const TtyWinszRequest *req = msg;
    const Tty *t = r->session->state;
    if (!t->provider || req->cols == 0 || req->rows == 0 || req->cols > MAX_CELLS ||
        req->rows > MAX_CELLS)
        return ERR_BADARG;
    Endpoint *ep = t->endpoint;
    if (ep->cols == req->cols && ep->rows == req->rows)
        return ZUZU_OK;
    ep->cols = req->cols;
    ep->rows = req->rows;
    for (Tty *c = NULL; (c = NextConsumer(ep, c)) != NULL;) {
        c->shm->ctl.winch_seq++;
        c->dirty = true;
    }
    return ZUZU_OK;
}

static Err OnGetWinsz(Request *r, const void *msg)
{
    (void)msg;
    const Tty *t = r->session->state;
    TtyWinszReply rep = {.cols = t->endpoint->cols, .rows = t->endpoint->rows};
    if (rep.cols == 0)
        return ERR_NOENT;
    return ReplyMessage(r, &rep, sizeof(rep));
}

static const Op kOps[] = {
    {TTY_SETMODE, sizeof(TtyModeRequest), OP_SESSION, OnSetMode},
    {TTY_GETMODE, sizeof(ProtoRequest), OP_SESSION, OnGetMode},
    {TTY_FOCUS, sizeof(ProtoRequest), OP_SESSION, OnFocus},
    {TTY_SETWINSZ, sizeof(TtyWinszRequest), OP_SESSION, OnSetWinsz},
    {TTY_GETWINSZ, sizeof(ProtoRequest), OP_SESSION, OnGetWinsz},
};

static const SessionClass kSessions = {
    .state_size = sizeof(Tty),
    .max = MAX_SESSIONS,
    .shm_min = sizeof(TtyShm),
    .shm_max = 4096,
    .start_min_len = sizeof(TtyStartRequest),
    .on_start = OnStart,
    .on_close = OnGone,
};

/* ---- routing ---- */

/** @brief Moves bytes on one endpoint. */
static void RouteEndpoint(const Endpoint *ep)
{
    /* Input for a program that has just closed waits for the next one. */
    if (!ep->fg || !ep->fg->session->ended)
        for (int i = 0; i < MAX_PROVIDERS; i++)
            if (ep->providers[i] && (ep->providers[i]->dir & TTY_DIR_IN))
                RouteInbound(ep->providers[i], ep->fg, ep);
    for (Tty *c = NULL; (c = NextConsumer(ep, c)) != NULL;)
        RouteOutbound(c, ep);
}

/** @brief After each pass of the loop: move bytes, then ring everyone whose page changed. */
static void RouteAll(void *ctx)
{
    (void)ctx;
    for (int i = 0; i < MAX_ENDPOINTS; i++)
        if (g_endpoints[i].in_use && HasProvider(&g_endpoints[i]))
            RouteEndpoint(&g_endpoints[i]);
    for (Session *s = g_server.sessions; s; s = s->next) {
        Tty *t = s->state;
        if (!s->started || !t->dirty)
            continue;
        t->dirty = false;
        (void)NotifySession(s);
    }
}

int main(void)
{
    static Loop loop;
    Err rc = InitLoop(&loop);
    if (rc == ZUZU_OK) {
        SetLoopPassHandler(&loop, RouteAll, NULL);
        rc = StartServer(&g_server, &loop,
                         &(ServerSpec){.name = TTY_SERVICE,
                                       .ops = kOps,
                                       .op_count = OP_COUNT(kOps),
                                       .sessions = &kSessions});
    }
    UserspaceDebugLog("ttysvc: %s rc=%d", rc == ZUZU_OK ? "up" : "cannot start", (int)rc);
    if (rc != ZUZU_OK)
        return rc;
    return RunLoop(&loop);
}
