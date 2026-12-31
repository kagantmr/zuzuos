/**
 * @file
 * @brief Client side of logsvc.
 */

#include <log/client.h>
#include <string.h>

/** @brief Ring size of a writer's pipe, in bytes. */
#define WRITER_RING 65536u
/** @brief Ring size of a reader's pipe, in bytes. */
#define READER_RING PIPE_SIZE_DEFAULT
/** @brief Bit of the client's event that logsvc signals. */
#define BELL_MASK 1u
/** @brief Longest wait for logsvc to answer an admin call, in milliseconds. */
#define ADMIN_TIMEOUT_MS 500

/**
 * @brief Copies a tag, padding it with zeros.
 *
 * @param[out] dst Receives the tag.
 * @param[in]  src NUL-terminated tag, cut if it is too long, or NULL for an empty one.
 */
static void PutSource(char dst[LOG_SOURCE_MAX], const char *src)
{
    size_t n = src ? strnlen(src, LOG_SOURCE_MAX) : 0;
    memset(dst, 0, LOG_SOURCE_MAX);
    if (n)
        memcpy(dst, src, n);
}

/**
 * @brief Opens a session and its pipe.
 *
 * @param[out] conn  Receives the session.
 * @param[out] event Receives the event logsvc signals.
 * @param[out] pipe  Receives the client's end of the pipe.
 * @param[in]  role  Which end that is.
 * @param[in]  start The SESSION_START request.
 * @return ZUZU_OK, or an error code; nothing is left open on failure.
 */
static Err Open(Conn *conn, Handle *event, PipeEnd *pipe, PipeRole role,
                const LogStartRequest *start)
{
    size_t ring = role == PIPE_WRITER ? WRITER_RING : READER_RING;
    TRY(CreateEvent(event));
    CallSpec call = {.req = start, .req_len = sizeof(*start)};
    Err rc = OpenConnection(conn, &(ConnSpec){.service = LOG_SERVICE,
                                              .shm_size = PIPE_HDR_SIZE + ring,
                                              .start = &call,
                                              .event = event,
                                              .event_bits = BELL_MASK});
    if (rc != ZUZU_OK) {
        CloseHandle(event);
        return rc;
    }
    PipeShm *shm = conn->shm.ptr;
    InitPipeView(pipe, role, &shm->ring, &shm->ctl, (uint8_t *)shm + PIPE_HDR_SIZE, ring, *event,
                 BELL_MASK, conn->bell, conn->bell_bits);
    return ZUZU_OK;
}

/**
 * @brief Closes what Open() opened.
 *
 * @param[in,out] conn  Session.
 * @param[in,out] event Event.
 * @param[in,out] pipe  Pipe.
 */
static void Close(Conn *conn, Handle *event, PipeEnd *pipe)
{
    if (!conn->open)
        return;
    MarkPipeClosed(pipe, pipe->role);
    ClosePipe(pipe);
    CloseConnection(conn);
    CloseHandle(event);
}

Err OpenLogWriter(LogWriter *w, const char *source)
{
    LogStartRequest req = {.op = SESSION_START, .kind = LOG_KIND_WRITER};
    PutSource(req.source, source);
    return Open(&w->conn, &w->event, &w->pipe, PIPE_WRITER, &req);
}

Err PutLogRecord(LogWriter *w, uint8_t level, const char *source, const char *msg, uint16_t len)
{
    if (!w->conn.open || !IsHandleAlive(w->conn.port))
        return ERR_DEAD;
    if (len > LOG_MSG_MAX)
        len = LOG_MSG_MAX;
    uint8_t rec[LOG_WIRE_SIZE(LOG_MSG_MAX)];
    size_t size = LOG_WIRE_SIZE(len);
    memset(rec, 0, size);
    LogWireHdr h = {.level = level, .length = len};
    PutSource(h.source, source);
    memcpy(rec, &h, sizeof(h));
    memcpy(rec + sizeof(h), msg, len);
    return TryWritePipe(&w->pipe, rec, size);
}

void CloseLogWriter(LogWriter *w) { Close(&w->conn, &w->event, &w->pipe); }

Err OpenLogReader(LogReader *r, const LogReaderSpec *spec)
{
    LogStartRequest req = {.op = SESSION_START,
                           .kind = LOG_KIND_READER,
                           .from_seq = spec->from_seq,
                           .flags = spec->flags,
                           .min_level = spec->min_level};
    PutSource(req.source, spec->source);
    return Open(&r->conn, &r->event, &r->pipe, PIPE_READER, &req);
}

/**
 * @brief Reads exactly @p n bytes.
 *
 * @param[in]  r       Reader.
 * @param[out] dst     Receives them.
 * @param[in]  n       How many.
 * @param[in]  timeout Longest wait for each part.
 * @return @p n, 0 if the pipe ended before the first byte, or an error code.
 */
static int ReadFull(LogReader *r, void *dst, size_t n, Duration timeout)
{
    size_t got = 0;
    while (got < n) {
        int k = ReadPipe(&r->pipe, (uint8_t *)dst + got, n - got, timeout);
        if (k == ERR_TIMEOUT && !IsHandleAlive(r->conn.port))
            return ERR_DEAD;
        if (k < 0)
            return k;
        if (k == 0)
            return got == 0 ? 0 : ERR_MALFORMED;
        got += (size_t)k;
    }
    return (int)n;
}

int ReadLogRecord(LogReader *r, LogEntryHdr *h, char *msg, Duration timeout)
{
    if (!r->conn.open)
        return ERR_NOTCONN;
    int rc = ReadFull(r, h, sizeof(*h), timeout);
    if (rc <= 0)
        return rc;
    if (h->length > LOG_MSG_MAX)
        return ERR_MALFORMED;
    /* logsvc writes whole records, so the rest is there already. */
    uint8_t body[LOG_ENTRY_SIZE(LOG_MSG_MAX) - sizeof(LogEntryHdr)];
    size_t n = LOG_ENTRY_SIZE(h->length) - sizeof(*h);
    if (n && ReadFull(r, body, n, TIMEOUT_POLL) != (int)n)
        return ERR_MALFORMED;
    memcpy(msg, body, h->length);
    return 1;
}

void CloseLogReader(LogReader *r) { Close(&r->conn, &r->event, &r->pipe); }

Err GetLogStats(LogStatsReply *out)
{
    Handle port;
    TRY(FindService(LOG_SERVICE, TIMEOUT_POLL, &port));
    ProtoRequest req = {.op = LOG_STATS};
    Err rc = CallService(port, &req, sizeof(req), out, sizeof(*out));
    CloseHandle(&port);
    return rc;
}

Err ClaimLogAdmin(Handle *admin)
{
    *admin = HANDLE_NONE;
    Handle port;
    TRY(FindService(LOG_SERVICE, TIMEOUT_POLL, &port));
    ProtoRequest req = {.op = LOG_CLAIM};
    CallSpec call = {.req = &req, .req_len = sizeof(req), .take = admin, .timeout = ADMIN_TIMEOUT_MS};
    Err rc = CallServiceEx(port, &call);
    CloseHandle(&port);
    return rc;
}

Err LogCrash(Handle admin, uint8_t level, const char *source, const char *msg, uint16_t len)
{
    if (len > LOG_CRASH_MSG_MAX)
        len = LOG_CRASH_MSG_MAX;
    LogCrashRequest req = {.op = LOG_CRASH, .level = level, .length = len};
    PutSource(req.source, source);
    memcpy(req.msg, msg, len);
    CallSpec call = {.req = &req,
                     .req_len = (uint32_t)offsetof(LogCrashRequest, msg) + len,
                     .timeout = ADMIN_TIMEOUT_MS};
    return CallServiceEx(admin, &call);
}
