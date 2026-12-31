/**
 * @file
 * @brief The file system service: serves proto/fs.h from one file system backend.
 *
 * The backend is mounted before the service registers, so no client can come too early.
 */

#include "backend/backend.h"
#include <msg/session.h>
#include <stdbool.h>
#include <string.h>
#include <util/udbg.h>

/** @brief Most clients at once. */
#define MAX_CLIENTS 32u
/** @brief Most files open at once, over all clients. */
#define MAX_FILES 64u
/** @brief Most files one client can have open. */
#define MAX_CLIENT_FILES 16u

/** @brief An open file. */
typedef struct {
    bool used;                                          /**< The entry is taken. */
    _Alignas(8) uint8_t backend[MAX_BACKEND_FILE_SIZE]; /**< The backend's own state. */
} File;

/** @brief A session's state. */
typedef struct {
    File *files[MAX_CLIENT_FILES]; /**< Open files by descriptor, or NULL. */
} Client;

static const fs_backend_t *const kFs = &fat_backend;
static void *g_ctx;
static File g_files[MAX_FILES];

/**
 * @brief Finds the backend file behind a descriptor.
 *
 * @param[in] r  The call.
 * @param[in] fd Descriptor from the request.
 * @return The backend's file, or NULL.
 */
static void *FileOf(const Request *r, uint32_t fd)
{
    const Client *c = r->session->state;
    return fd < MAX_CLIENT_FILES && c->files[fd] ? c->files[fd]->backend : NULL;
}

/**
 * @brief Copies a NUL-terminated path out of shared memory.
 *
 * @param[in]     r    The call.
 * @param[in,out] off  Where it starts; moved past its NUL.
 * @param[in]     end  Where the request's payload ends.
 * @param[out]    path Receives the path.
 * @return ZUZU_OK, or ERR_BADARG if there is no whole path.
 */
static Err TakePath(const Request *r, uint32_t *off, uint32_t end, char path[FSD_PATH_MAX])
{
    const Shm *shm = &r->session->shm;
    if (end > shm->size || *off >= end)
        return ERR_BADARG;
    uint32_t n = end - *off < FSD_PATH_MAX ? end - *off : FSD_PATH_MAX;
    memcpy(path, (const char *)shm->ptr + *off, n);
    const char *nul = memchr(path, '\0', n);
    if (!nul)
        return ERR_BADARG;
    *off += (uint32_t)(nul - path) + 1;
    return ZUZU_OK;
}

static Err OnOpen(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    Client *c = r->session->state;
    char path[FSD_PATH_MAX];
    uint32_t off = 0;
    TRY(TakePath(r, &off, req->len, path));

    uint32_t fd = 0, slot = 0;
    while (fd < MAX_CLIENT_FILES && c->files[fd])
        fd++;
    while (slot < MAX_FILES && g_files[slot].used)
        slot++;
    if (fd == MAX_CLIENT_FILES || slot == MAX_FILES)
        return ERR_BUFFULL;

    File *f = &g_files[slot];
    memset(f, 0, sizeof(*f));
    TRY(kFs->open(g_ctx, f->backend, path, req->mode));
    f->used = true;
    c->files[fd] = f;
    FsdOpenReply rep = {.fd = fd};
    return ReplyMessage(r, &rep, sizeof(rep));
}

/**
 * @brief Closes one file of a client.
 *
 * @param[in] c  The client.
 * @param[in] fd An open descriptor.
 * @return The backend's result; the descriptor is free either way.
 */
static Err CloseOpenFile(Client *c, uint32_t fd)
{
    Err rc = kFs->close(g_ctx, c->files[fd]->backend);
    c->files[fd]->used = false;
    c->files[fd] = NULL;
    return rc;
}

static Err OnCloseFile(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    if (!FileOf(r, req->fd))
        return ERR_NOENT;
    return CloseOpenFile(r->session->state, req->fd);
}

static Err OnRead(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    void *file = FileOf(r, req->fd);
    if (!file)
        return ERR_NOENT;
    const Shm *shm = &r->session->shm;
    uint32_t len = req->len < shm->size ? req->len : (uint32_t)shm->size;
    FsdCountReply rep = {0};
    TRY(kFs->read(g_ctx, file, shm->ptr, len, &rep.count));
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnWrite(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    void *file = FileOf(r, req->fd);
    if (!file)
        return ERR_NOENT;
    const Shm *shm = &r->session->shm;
    uint32_t len = req->len < shm->size ? req->len : (uint32_t)shm->size;
    FsdCountReply rep = {0};
    TRY(kFs->write(g_ctx, file, shm->ptr, len, &rep.count));
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnReadObj(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    void *file = FileOf(r, req->fd);
    if (!file)
        return ERR_NOENT;
    Handle mem;
    TRY(TakeRequestHandle(r, &mem));
    Shm obj;
    Err rc = MapSharedMemory(&obj, mem, PROT_READ | PROT_WRITE);
    if (rc != ZUZU_OK) {
        CloseHandle(&mem);
        return rc;
    }
    FsdCountReply rep = {0};
    if (req->offset < 0 || (uint64_t)req->offset > obj.size ||
        req->len > obj.size - (size_t)req->offset)
        rc = ERR_BADARG;
    else
        rc = kFs->read(g_ctx, file, (uint8_t *)obj.ptr + req->offset, req->len, &rep.count);
    FreeSharedMemory(&obj);
    TRY(rc);
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnSeek(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    void *file = FileOf(r, req->fd);
    if (!file)
        return ERR_NOENT;
    FsdSeekReply rep = {0};
    TRY(kFs->seek(g_ctx, file, req->offset, req->whence, &rep.offset));
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnStat(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    char path[FSD_PATH_MAX];
    uint32_t off = 0;
    TRY(TakePath(r, &off, req->len, path));
    FsdStatReply rep = {0};
    TRY(kFs->stat(g_ctx, path, &rep.stat));
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnFstat(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    void *file = FileOf(r, req->fd);
    if (!file)
        return ERR_NOENT;

    /* The backend has no fstat, so seek to the end and back. */
    int64_t cur = 0, end = 0, back = 0;
    TRY(kFs->seek(g_ctx, file, 0, FSD_SEEK_CUR, &cur));
    TRY(kFs->seek(g_ctx, file, 0, FSD_SEEK_END, &end));
    TRY(kFs->seek(g_ctx, file, cur, FSD_SEEK_SET, &back));
    FsdStatReply rep = {.stat = {.size = (uint32_t)end, .type = FSD_TYPE_FILE}};
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnReadDir(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    char path[FSD_PATH_MAX];
    uint32_t off = 0;
    TRY(TakePath(r, &off, req->len, path));
    if (req->offset < 0 || req->offset > UINT32_MAX)
        return ERR_BADARG;
    const Shm *shm = &r->session->shm;
    FsdCountReply rep = {0};
    TRY(kFs->readdir(g_ctx, path, (uint32_t)req->offset, shm->ptr,
                     (uint32_t)(shm->size / sizeof(FsdDirEntry)), &rep.count));
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnUnlink(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    char path[FSD_PATH_MAX];
    uint32_t off = 0;
    TRY(TakePath(r, &off, req->len, path));
    return kFs->unlink(g_ctx, path);
}

static Err OnMkdir(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    char path[FSD_PATH_MAX];
    uint32_t off = 0;
    TRY(TakePath(r, &off, req->len, path));
    return kFs->mkdir(g_ctx, path);
}

static Err OnSync(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    void *file = FileOf(r, req->fd);
    if (!file)
        return ERR_NOENT;
    return kFs->sync(g_ctx, file);
}

static Err OnSpace(Request *r, const void *msg)
{
    (void)msg;
    FsdSpaceReply rep = {0};
    TRY(kFs->space(g_ctx, &rep.space));
    return ReplyMessage(r, &rep, sizeof(rep));
}

static Err OnRename(Request *r, const void *msg)
{
    const FsdRequest *req = msg;
    char from[FSD_PATH_MAX], to[FSD_PATH_MAX];
    uint32_t off = 0;
    TRY(TakePath(r, &off, req->len, from));
    TRY(TakePath(r, &off, req->len, to));
    if (to[0] == '\0')
        return ERR_BADARG;
    return kFs->rename(g_ctx, from, to);
}

/**
 * @brief Closes the files a client left open.
 *
 * @param[in] s Its session.
 */
static void OnGone(Session *s)
{
    Client *c = s->state;
    for (uint32_t fd = 0; fd < MAX_CLIENT_FILES; fd++)
        if (c->files[fd])
            (void)CloseOpenFile(c, fd);
}

#define FS_OP(op, flags, fn) {op, sizeof(FsdRequest), OP_SESSION | (flags), fn}
static const Op kOps[] = {
    FS_OP(FSD_OPEN, 0, OnOpen),
    FS_OP(FSD_CLOSE, 0, OnCloseFile),
    FS_OP(FSD_READ, 0, OnRead),
    FS_OP(FSD_WRITE, 0, OnWrite),
    FS_OP(FSD_SEEK, 0, OnSeek),
    FS_OP(FSD_STAT, 0, OnStat),
    FS_OP(FSD_FSTAT, 0, OnFstat),
    FS_OP(FSD_READDIR, 0, OnReadDir),
    FS_OP(FSD_UNLINK, 0, OnUnlink),
    FS_OP(FSD_RENAME, 0, OnRename),
    FS_OP(FSD_READ_OBJ, OP_HANDLE, OnReadObj),
    FS_OP(FSD_MKDIR, 0, OnMkdir),
    FS_OP(FSD_SYNC, 0, OnSync),
    FS_OP(FSD_SPACE, 0, OnSpace),
};

static const SessionClass kSessions = {
    .state_size = sizeof(Client),
    .max = MAX_CLIENTS,
    .shm_min = FSD_SHM_MIN,
    .shm_max = FSD_SHM_MAX,
    .on_close = OnGone,
};

int main(void)
{
    static Loop loop;
    static Server server;
    Err rc = kFs->mount(&g_ctx);
    if (rc != ZUZU_OK) {
        UserspaceDebugLog("fsd: mount failed: %d", (int)rc);
        return 1;
    }
    rc = InitLoop(&loop);
    if (rc == ZUZU_OK)
        rc = StartServer(&server, &loop,
                         &(ServerSpec){.name = FSD_SERVICE,
                                       .ops = kOps,
                                       .op_count = OP_COUNT(kOps),
                                       .sessions = &kSessions});
    if (rc != ZUZU_OK) {
        UserspaceDebugLog("fsd: cannot start: %d", (int)rc);
        return 1;
    }
    UserspaceDebugLog("fsd: ready");
    return RunLoop(&loop);
}
