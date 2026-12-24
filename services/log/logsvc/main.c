/**
 * @file
 * @brief The log service: collects records from every program, keeps the newest and hands them out.
 */

#include "ring.h"
#include <msg/session.h>
#include <string.h>
#include <zuzu/pipe.h>
#include <zuzu/uptime.h>

/** @brief Most writers and readers at once. */
#define MAX_SESSIONS 64u
/** @brief Largest pipe a session may bring, header included. */
#define MAX_PIPE_SHM (PIPE_HDR_SIZE + 65536u)
/** @brief Bytes of history. */
#define HISTORY_SIZE 65536u
/** @brief Bytes of crash history. */
#define CRASH_SIZE 8192u
/** @brief Sources with their own least level. */
#define MAX_SOURCE_LEVELS 8

/** @brief A session's state. */
typedef struct {
    PipeEnd pipe;                /**< Our end of its pipe. */
    uint32_t kind;               /**< LOG_KIND_WRITER or LOG_KIND_READER. */
    char source[LOG_SOURCE_MAX]; /**< Writer: tag of untagged records. Reader: the tag it wants. */
    uint8_t min_level;           /**< Reader: skip records below this. */
    bool follow;                 /**< Reader: wait for new records after the last. */
    bool finished;               /**< Reader: it gets nothing more. */
    uint32_t cursor;             /**< Reader: next sequence number wanted. */
    uint64_t hist_pos;           /**< Reader: where to resume in the history. */
    uint64_t crash_pos;          /**< Reader: where to resume in the crash history. */
} Client;

/** @brief A source's own least level. */
typedef struct {
    bool used;                   /**< The entry is in use. */
    uint8_t level;               /**< Records from the source below this are dropped. */
    char source[LOG_SOURCE_MAX]; /**< The source. */
} SourceLevel;

static uint8_t g_hist_buf[HISTORY_SIZE];
static uint8_t g_crash_buf[CRASH_SIZE];
static Ring g_hist = {.buf = g_hist_buf, .size = sizeof(g_hist_buf)};
static Ring g_crash = {.buf = g_crash_buf, .size = sizeof(g_crash_buf)};
static SourceLevel g_levels[MAX_SOURCE_LEVELS];
static Server g_server; /* the public service */
static Server g_admin;  /* unnamed; LOG_CLAIM hands out its port */
static bool g_admin_claimed;
static uint32_t g_seq;
static uint32_t g_malformed;
static uint32_t g_dropped; /* by sessions that have closed */

/* ---- records ---- */

/**
 * @brief Make a source tag comparable: printable bytes up to the first NUL, zero after.
 * @param[out] dst The cleaned tag.
 * @param[in]  src The tag as a client sent it.
 */
static void CleanSource(char dst[LOG_SOURCE_MAX], const char src[LOG_SOURCE_MAX])
{
    bool end = false;
    for (int i = 0; i < LOG_SOURCE_MAX; i++) {
        unsigned char ch = (unsigned char)src[i];
        if (end || ch == '\0') {
            end = true;
            dst[i] = '\0';
        } else {
            dst[i] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '?';
        }
    }
}

/**
 * @brief The lowest level a source may log at.
 * @param[in] source A cleaned tag.
 * @return Its own minimum, or 0.
 */
static uint8_t SourceMin(const char source[LOG_SOURCE_MAX])
{
    for (int i = 0; i < MAX_SOURCE_LEVELS; i++) {
        if (g_levels[i].used && memcmp(g_levels[i].source, source, LOG_SOURCE_MAX) == 0)
            return g_levels[i].level;
    }
    return 0;
}

/**
 * @brief Stamps a valid record and stores it.
 *
 * @param[in] client What to put in LogEntryHdr.client.
 * @param[in] h      The client's header.
 * @param[in] msg    The message, @p h->length bytes.
 * @param[in] ring   Where to keep it.
 */
static void Store(uint8_t client, const LogWireHdr *h, const uint8_t *msg, Ring *ring)
{
    LogEntryHdr e = {.timestamp_us = GetUptimeUs(),
                     .seq = g_seq,
                     .length = h->length,
                     .level = h->level,
                     .client = client};
    CleanSource(e.source, h->source);
    if (ring == &g_hist && e.level < SourceMin(e.source))
        return;
    g_seq++;
    RingAppend(ring, &e, msg);
}

/**
 * @brief Read exactly @p n bytes already known to be in the ring.
 * @param[in]  r   The reading end.
 * @param[out] dst Destination.
 * @param[in]  n   Bytes to read.
 * @return true if all @p n bytes were read.
 */
static bool ReadExact(PipeEnd *r, void *dst, size_t n)
{
    uint8_t *p = dst;
    while (n > 0) {
        int got = ReadPipe(r, p, n, TIMEOUT_POLL);
        if (got <= 0)
            return false;
        p += got;
        n -= (size_t)got;
    }
    return true;
}

/**
 * @brief Reads and stores one record.
 *
 * @param[in] s     A writer's session.
 * @param[in] avail Bytes in its pipe, not 0.
 * @return false if the pipe holds garbage.
 */
static bool TakeRecord(Session *s, uint32_t avail)
{
    Client *c = s->state;
    LogWireHdr h;
    if (avail < sizeof(h) || !ReadExact(&c->pipe, &h, sizeof(h)))
        return false;
    if (h.level > LOG_LEVEL_LAST || h.length > LOG_MSG_MAX)
        return false;
    uint8_t msg[LOG_WIRE_SIZE(LOG_MSG_MAX) - sizeof(LogWireHdr)];
    size_t body = LOG_WIRE_SIZE(h.length) - sizeof(h);
    if (avail < sizeof(h) + body || !ReadExact(&c->pipe, msg, body))
        return false;
    if (h.source[0] == '\0')
        memcpy(h.source, c->source, LOG_SOURCE_MAX);
    Store((uint8_t)(s->id % LOG_CLIENT_CRASH), &h, msg, &g_hist);
    return true;
}

/**
 * @brief Stores every record a writer has sent.
 *
 * A writer publishes whole records, so if one is bad there is no telling where the next one starts:
 * everything in the pipe is thrown away.
 *
 * @param[in] s A writer's session.
 */
static void Drain(Session *s)
{
    Client *c = s->state;
    uint32_t avail;
    while ((avail = GetPipeAvail(&c->pipe)) > 0) {
        if (TakeRecord(s, avail))
            continue;
        g_malformed++;
        uint8_t scratch[64];
        while (ReadPipe(&c->pipe, scratch, sizeof(scratch), TIMEOUT_POLL) > 0)
            ;
        return;
    }
}

/**
 * @brief Sends a reader every record it still wants that fits in its pipe.
 *
 * @param[in] c A reader.
 */
static void Feed(Client *c)
{
    while (!c->finished) {
        Found a = RingFind(&g_hist, &c->hist_pos, c->cursor);
        Found b = RingFind(&g_crash, &c->crash_pos, c->cursor);
        bool crash = b.ok && (!a.ok || SeqLess(b.h.seq, a.h.seq));
        const Found *f = crash ? &b : &a;
        const Ring *ring = crash ? &g_crash : &g_hist;
        if (!f->ok) {
            if (!c->follow) {
                MarkPipeClosed(&c->pipe, PIPE_WRITER);
                c->finished = true;
            }
            return;
        }

        uint32_t size = (uint32_t)LOG_ENTRY_SIZE(f->h.length);
        bool wanted = f->h.level >= c->min_level &&
                      (c->source[0] == '\0' || memcmp(f->h.source, c->source, LOG_SOURCE_MAX) == 0);
        if (wanted) {
            if (GetPipeFree(&c->pipe) < size)
                return;
            uint8_t buf[LOG_ENTRY_SIZE(LOG_MSG_MAX)];
            RingGet(ring, (uint32_t)(f->pos - ring->base), buf, size);
            if (TryWritePipe(&c->pipe, buf, size) != ZUZU_OK) {
                c->finished = true;
                return;
            }
        }
        c->cursor = f->h.seq + 1;
        *(crash ? &c->crash_pos : &c->hist_pos) = f->pos + size;
    }
}

/* ---- sessions ---- */

static Err OnStart(Request *r, const void *msg)
{
    const LogStartRequest *req = msg;
    Session *s = r->session;
    Client *c = s->state;
    size_t ring = s->shm.size - PIPE_HDR_SIZE;
    if ((ring & (ring - 1)) != 0 || req->min_level > LOG_LEVEL_LAST ||
        (req->flags & ~LOG_READ_FOLLOW) ||
        (req->kind != LOG_KIND_WRITER && req->kind != LOG_KIND_READER))
        return ERR_BADARG;

    c->kind = req->kind;
    c->follow = (req->flags & LOG_READ_FOLLOW) != 0;
    c->min_level = (uint8_t)req->min_level;
    c->cursor = req->from_seq;
    CleanSource(c->source, req->source);
    PipeShm *shm = s->shm.ptr;
    InitPipeView(&c->pipe, c->kind == LOG_KIND_WRITER ? PIPE_READER : PIPE_WRITER, &shm->ring,
                 &shm->ctl, (uint8_t *)shm + PIPE_HDR_SIZE, ring, HANDLE_NONE, 0, s->bell,
                 s->bell_bits);
    return ZUZU_OK;
}

/**
 * @brief A client has written or read.
 *
 * @param[in] s Its session.
 */
static void OnBell(Session *s)
{
    const Client *c = s->state;
    if (c->kind == LOG_KIND_WRITER)
        Drain(s);
}

/**
 * @brief A client is gone: keep what it wrote last.
 *
 * @param[in] s Its session.
 */
static void OnGone(Session *s)
{
    Client *c = s->state;
    if (c->kind == LOG_KIND_WRITER) {
        Drain(s);
        g_dropped += GetPipeDropped(&c->pipe);
    }
    MarkPipeClosed(&c->pipe, c->pipe.role);
}

/**
 * @brief After each pass of the loop: pass new records on to the readers.
 *
 * @param[in] ctx Unused.
 */
static void FeedAll(void *ctx)
{
    (void)ctx;
    for (Session *s = g_server.sessions; s; s = s->next) {
        Client *c = s->state;
        if (s->started && !s->ended && c->kind == LOG_KIND_READER)
            Feed(c);
    }
}

/* ---- ops ---- */

static Err OnSetLevel(Request *r, const void *msg)
{
    const LogLevelRequest *req = msg;
    char src[LOG_SOURCE_MAX];
    CleanSource(src, req->source);
    if (r->session) {
        const Client *c = r->session->state;
        if (memcmp(src, c->source, LOG_SOURCE_MAX) != 0)
            return ERR_NOPERM;
    }
    if (src[0] == '\0' || req->level > LOG_LEVEL_LAST)
        return ERR_BADARG;

    SourceLevel *entry = NULL;
    for (int i = 0; i < MAX_SOURCE_LEVELS; i++) {
        SourceLevel *l = &g_levels[i];
        if (l->used && memcmp(l->source, src, LOG_SOURCE_MAX) == 0) {
            entry = l;
            break;
        }
        if (!l->used && !entry)
            entry = l;
    }
    if (!entry)
        return ERR_NOMEM;
    entry->used = req->level != 0;
    entry->level = (uint8_t)req->level;
    memcpy(entry->source, src, LOG_SOURCE_MAX);
    return ZUZU_OK;
}

static Err OnStats(Request *r, const void *msg)
{
    (void)msg;
    LogStatsReply rep = {.sessions = g_server.open,
                         .next_seq = g_seq,
                         .records = g_hist.count + g_crash.count,
                         .dropped = g_dropped,
                         .malformed = g_malformed};
    for (const Session *s = g_server.sessions; s; s = s->next) {
        const Client *c = s->state;
        if (s->started && c->kind == LOG_KIND_WRITER)
            rep.dropped += GetPipeDropped(&c->pipe);
    }
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnClaim(Request *r, const void *msg)
{
    (void)msg;
    if (g_admin_claimed)
        return ERR_BUSY;
    TRY(ReplyWithHandle(r, NULL, 0, g_admin.port, PERM_SEND));
    g_admin_claimed = true;
    return ZUZU_OK;
}

static Err OnCrash(Request *r, const void *msg)
{
    const LogCrashRequest *req = msg;
    if (req->level > LOG_LEVEL_LAST || req->length > LOG_CRASH_MSG_MAX ||
        r->len < offsetof(LogCrashRequest, msg) + req->length)
        return ERR_BADARG;
    LogWireHdr h = {.level = req->level, .length = req->length};
    memcpy(h.source, req->source, LOG_SOURCE_MAX);
    Store(LOG_CLIENT_CRASH, &h, (const uint8_t *)req->msg, &g_crash);
    return ZUZU_OK;
}

static const Op kOps[] = {
    {LOG_SETLEVEL, sizeof(LogLevelRequest), OP_SESSION, OnSetLevel},
    {LOG_STATS, sizeof(ProtoRequest), 0, OnStats},
    {LOG_CLAIM, sizeof(ProtoRequest), 0, OnClaim},
};

static const Op kAdminOps[] = {
    {LOG_SETLEVEL, sizeof(LogLevelRequest), 0, OnSetLevel},
    {LOG_CRASH, offsetof(LogCrashRequest, msg), 0, OnCrash},
};

static const SessionClass kSessions = {
    .state_size = sizeof(Client),
    .max = MAX_SESSIONS,
    .shm_min = PIPE_HDR_SIZE + PIPE_SIZE_MIN,
    .shm_max = MAX_PIPE_SHM,
    .start_min_len = sizeof(LogStartRequest),
    .on_start = OnStart,
    .on_bell = OnBell,
    .on_close = OnGone,
};

int main(void)
{
    static Loop loop;
    TRY(InitLoop(&loop));
    SetLoopPassHandler(&loop, FeedAll, NULL);
    TRY(StartServer(&g_admin, &loop,
                    &(ServerSpec){.ops = kAdminOps, .op_count = OP_COUNT(kAdminOps)}));
    TRY(StartServer(
        &g_server, &loop,
        &(ServerSpec){
            .name = LOG_SERVICE, .ops = kOps, .op_count = OP_COUNT(kOps), .sessions = &kSessions}));
    return RunLoop(&loop);
}
