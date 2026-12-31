/**
 * @file
 * @brief Client side of the fsd protocol.
 */

#include <fs/fsd_client.h>
#include <string.h>
#include <zuzu/zuzu.h>

/** @brief Page size, in bytes. */
#define MEM_PAGE 4096u

Err ConnectFsWait(FsdConn *c, uint32_t want_size, Duration timeout)
{
    if (c->ready)
        return ZUZU_OK;
    if (want_size < FSD_SHM_MIN)
        want_size = FSD_SHM_MIN;
    if (want_size > FSD_SHM_MAX)
        want_size = FSD_SHM_MAX;
    TRY(OpenConnection(
        &c->conn, &(ConnSpec){.service = FSD_SERVICE, .timeout = timeout, .shm_size = want_size}));
    c->buf = c->conn.shm.ptr;
    c->size = (uint32_t)c->conn.shm.size;
    c->ready = true;
    return ZUZU_OK;
}

Err ConnectFs(FsdConn *c, uint32_t want_size) { return ConnectFsWait(c, want_size, TIMEOUT_POLL); }

void DisconnectFs(FsdConn *c)
{
    CloseConnection(&c->conn);
    c->buf = NULL;
    c->size = 0;
    c->ready = false;
}

/**
 * @brief Sends a request on the session.
 *
 * @param[in]  c        Connection.
 * @param[in]  req      Request.
 * @param[out] rep      Receives the reply; NULL to look at the status only.
 * @param[in]  rep_size Its size in bytes.
 * @return As CallService(), or ERR_NOTCONN if the connection is not open.
 */
static Err Send(const FsdConn *c, const FsdRequest *req, void *rep, uint32_t rep_size)
{
    if (!c->ready)
        return ERR_NOTCONN;
    return CallService(c->conn.port, req, sizeof(*req), rep, rep_size);
}

/**
 * @brief Sends a request about a path, copied into the shared memory.
 *
 * @param[in]     c        Connection.
 * @param[in,out] req      Request; its @c len is filled in.
 * @param[in]     path     NUL-terminated path.
 * @param[out]    rep      Receives the reply; NULL to look at the status only.
 * @param[in]     rep_size Its size in bytes.
 * @return As Send(), or ERR_OVERFLOW if the path is too long.
 */
static Err SendPath(const FsdConn *c, FsdRequest *req, const char *path, void *rep,
                    uint32_t rep_size)
{
    size_t n = strlen(path) + 1;
    if (n > FSD_PATH_MAX)
        return ERR_OVERFLOW;
    if (!c->ready)
        return ERR_NOTCONN;
    memcpy(c->buf, path, n);
    req->len = (uint32_t)n;
    return Send(c, req, rep, rep_size);
}

Err OpenFile(FsdConn *c, const char *path, uint32_t mode, uint32_t *fd)
{
    FsdRequest req = {.op = FSD_OPEN, .mode = mode};
    FsdOpenReply rep;
    TRY(SendPath(c, &req, path, &rep, sizeof(rep)));
    if (fd)
        *fd = rep.fd;
    return ZUZU_OK;
}

Err CloseFile(FsdConn *c, uint32_t fd)
{
    FsdRequest req = {.op = FSD_CLOSE, .fd = fd};
    return Send(c, &req, NULL, 0);
}

Err ReadFile(FsdConn *c, uint32_t fd, void *dst, uint32_t count, uint32_t *got)
{
    if (count > c->size)
        count = c->size;
    FsdRequest req = {.op = FSD_READ, .fd = fd, .len = count};
    FsdCountReply rep;
    TRY(Send(c, &req, &rep, sizeof(rep)));
    uint32_t n = rep.count < count ? rep.count : count;
    if (n && dst)
        memcpy(dst, c->buf, n);
    if (got)
        *got = n;
    return ZUZU_OK;
}

Err ReadFileToMem(FsdConn *c, uint32_t fd, Handle obj, uint32_t obj_off, uint32_t count,
                  uint32_t *got)
{
    if (!c->ready)
        return ERR_NOTCONN;
    FsdRequest req = {.op = FSD_READ_OBJ, .fd = fd, .offset = obj_off, .len = count};
    FsdCountReply rep;
    CallSpec call = {.req = &req,
                     .req_len = sizeof(req),
                     .rep = &rep,
                     .rep_size = sizeof(rep),
                     .give = &obj,
                     .give_perms = PERM_MAP | PERM_WRITE};
    TRY(CallServiceEx(c->conn.port, &call));
    if (got)
        *got = rep.count < count ? rep.count : count;
    return ZUZU_OK;
}

Err WriteFile(FsdConn *c, uint32_t fd, const void *src, uint32_t count, uint32_t *put)
{
    if (count > c->size)
        count = c->size;
    if (count)
        memcpy(c->buf, src, count);
    FsdRequest req = {.op = FSD_WRITE, .fd = fd, .len = count};
    FsdCountReply rep;
    TRY(Send(c, &req, &rep, sizeof(rep)));
    if (put)
        *put = rep.count;
    return ZUZU_OK;
}

Err SeekFile(FsdConn *c, uint32_t fd, int64_t offset, uint32_t whence, int64_t *newpos)
{
    FsdRequest req = {.op = FSD_SEEK, .fd = fd, .offset = offset, .whence = whence};
    FsdSeekReply rep;
    TRY(Send(c, &req, &rep, sizeof(rep)));
    if (newpos)
        *newpos = rep.offset;
    return ZUZU_OK;
}

Err GetFileStat(FsdConn *c, const char *path, FsdStat *st)
{
    FsdRequest req = {.op = FSD_STAT};
    FsdStatReply rep;
    TRY(SendPath(c, &req, path, &rep, sizeof(rep)));
    if (st)
        *st = rep.stat;
    return ZUZU_OK;
}

Err GetOpenFileStat(FsdConn *c, uint32_t fd, FsdStat *st)
{
    FsdRequest req = {.op = FSD_FSTAT, .fd = fd};
    FsdStatReply rep;
    TRY(Send(c, &req, &rep, sizeof(rep)));
    if (st)
        *st = rep.stat;
    return ZUZU_OK;
}

Err ReadDirectory(FsdConn *c, const char *path, uint32_t start, FsdDirEntry *out, uint32_t max,
                  uint32_t *count)
{
    FsdRequest req = {.op = FSD_READDIR, .offset = start};
    FsdCountReply rep;
    TRY(SendPath(c, &req, path, &rep, sizeof(rep)));
    uint32_t got = rep.count < max ? rep.count : max;
    if (got > c->size / sizeof(FsdDirEntry))
        return ERR_MALFORMED;
    if (out && got)
        memcpy(out, c->buf, (size_t)got * sizeof(FsdDirEntry));
    if (count)
        *count = got;
    return ZUZU_OK;
}

Err DeleteFile(FsdConn *c, const char *path)
{
    FsdRequest req = {.op = FSD_UNLINK};
    return SendPath(c, &req, path, NULL, 0);
}

Err MakeDirectory(FsdConn *c, const char *path)
{
    FsdRequest req = {.op = FSD_MKDIR};
    return SendPath(c, &req, path, NULL, 0);
}

Err GetDiskSpace(FsdConn *c, FsdSpace *out)
{
    FsdRequest req = {.op = FSD_SPACE};
    FsdSpaceReply rep;
    TRY(Send(c, &req, &rep, sizeof(rep)));
    *out = rep.space;
    return ZUZU_OK;
}

Err SyncFile(FsdConn *c, uint32_t fd)
{
    FsdRequest req = {.op = FSD_SYNC, .fd = fd};
    return Send(c, &req, NULL, 0);
}

Err RenameFile(FsdConn *c, const char *from, const char *to)
{
    size_t a = strlen(from) + 1, b = strlen(to) + 1;
    if (a > FSD_PATH_MAX || b > FSD_PATH_MAX)
        return ERR_OVERFLOW;
    if (!c->ready)
        return ERR_NOTCONN;
    memcpy(c->buf, from, a);
    memcpy(c->buf + a, to, b);
    FsdRequest req = {.op = FSD_RENAME, .len = (uint32_t)(a + b)};
    return Send(c, &req, NULL, 0);
}

Err ReadImageFile(FsdConn *c, const char *path, Handle *obj, size_t *len)
{
    FsdStat st;
    TRY(GetFileStat(c, path, &st));
    if (st.type != FSD_TYPE_FILE || st.size == 0)
        return ERR_BADARG;

    uint32_t fd;
    TRY(OpenFile(c, path, FSD_MODE_READ, &fd));
    Handle mem = CreateMem((st.size + MEM_PAGE - 1) / MEM_PAGE, 0);
    Err rc = mem < 0 ? (Err)mem : ZUZU_OK;
    for (uint32_t off = 0; rc == ZUZU_OK && off < st.size;) {
        uint32_t got = 0;
        rc = ReadFileToMem(c, fd, mem, off, st.size - off, &got);
        if (rc == ZUZU_OK && got == 0)
            rc = ERR_IO;
        off += got;
    }
    CloseFile(c, fd);
    if (rc != ZUZU_OK) {
        CloseHandle(&mem);
        return rc;
    }
    *obj = mem;
    *len = st.size;
    return ZUZU_OK;
}
