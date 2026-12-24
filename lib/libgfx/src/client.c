/**
 * @file
 * @brief Client side of gfxsvc.
 */

#include <gfx/client.h>
#include <zuzu/handle.h>
#include <zuzu/uptime.h>
#include <zuzu/zuzu.h>

/** @brief Milliseconds between looks for a display. */
#define RETRY_MS 10

/**
 * @brief Calls gfxsvc outside a session.
 *
 * @param[in]  req      Request.
 * @param[in]  req_len  Its length.
 * @param[out] rep      Receives the reply; NULL to look at the status only.
 * @param[in]  rep_size Its size.
 * @return ZUZU_OK, or an error code.
 */
static Err CallPublic(const void *req, uint32_t req_len, void *rep, uint32_t rep_size)
{
    Handle port;
    TRY(FindService(GFX_SERVICE, TIMEOUT_POLL, &port));
    Err rc = CallService(port, req, req_len, rep, rep_size);
    CloseHandle(&port);
    return rc;
}

/**
 * @brief Calls gfxsvc with one argument.
 *
 * @param[in] c   Virtual terminal.
 * @param[in] op  Op.
 * @param[in] arg Its argument.
 * @return ZUZU_OK, or an error code.
 */
static Err CallArg(const GfxConn *c, uint32_t op, uint32_t arg)
{
    GfxArgRequest req = {.op = op, .arg = arg};
    return CallService(c->conn.port, &req, sizeof(req), NULL, 0);
}

Err GetDisplayInfo(GfxInfo *info)
{
    return CallPublic(&(ProtoRequest){.op = GFX_INFO}, sizeof(ProtoRequest), info, sizeof(*info));
}

Err SwitchDisplay(uint32_t vt)
{
    GfxArgRequest req = {.op = GFX_SWITCH, .arg = vt};
    return CallPublic(&req, sizeof(req), NULL, 0);
}

Err OpenDisplay(GfxConn *c, const GfxSpec *spec)
{
    *c = (GfxConn){0};
    uint64_t start = GetUptimeMs();
    Err rc;
    while ((rc = GetDisplayInfo(&c->info)) == ERR_NOENT && GetUptimeMs() - start < spec->timeout)
        Sleep(RETRY_MS);
    TRY(rc);

    Handle fb = HANDLE_NONE;
    ProtoRequest req = {.op = SESSION_START};
    CallSpec open = {.req = &req,
                     .req_len = sizeof(req),
                     .rep = &c->info,
                     .rep_size = sizeof(c->info),
                     .take = &fb};
    TRY(OpenConnection(&c->conn, &(ConnSpec){.service = GFX_SERVICE,
                                             .shm_size = sizeof(GfxShm),
                                             .start = &open,
                                             .loop = spec->loop,
                                             .on_bell = spec->on_bell,
                                             .ctx = spec->ctx}));
    c->shm = c->conn.shm.ptr;
    rc = MapSharedMemory(&c->fb, fb, PROT_RW);
    if (rc != ZUZU_OK) {
        CloseHandle(&fb);
        CloseDisplay(c);
    }
    return rc;
}

uint32_t GetDisplayEvents(const GfxConn *c)
{
    return __atomic_exchange_n(&c->shm->events, 0, __ATOMIC_ACQUIRE);
}

uint32_t ReadDisplayInput(const GfxConn *c, InputEvent *out, uint32_t max)
{
    return ReadInputRing(&c->shm->input, out, max);
}

Err FlipDisplay(const GfxConn *c, uint32_t image) { return CallArg(c, GFX_FLIP, image); }

Err SetDisplayVsync(const GfxConn *c, bool on) { return CallArg(c, GFX_VSYNC, on); }

Err AckDisplayDeactivate(const GfxConn *c)
{
    ProtoRequest req = {.op = GFX_DEACTIVATED};
    return CallService(c->conn.port, &req, sizeof(req), NULL, 0);
}

void CloseDisplay(GfxConn *c)
{
    FreeSharedMemory(&c->fb);
    CloseConnection(&c->conn);
    c->shm = NULL;
}
